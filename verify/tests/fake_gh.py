#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
"""A stand-in for gh in the tests of the release scripts.

It answers from the JSON file $FAKE_GH, which a test writes with fake_gh.py
--state (see release_gate_test.sh), and fails on a call it does not know.
The state holds:
  trees      {commit: {path: content}}, the files of the kit
  runs       [{id, repo, workflow, head_sha, event, title, status,
               conclusion, created_at, run_attempt}]
  artifacts  [{id, repo, run, name, created_at, content}]
  jobs       [{id, run, name, conclusion, run_attempt, log, said, status,
               labels, started_at, completed_at}]: said is the annotation of
             the job
  no_jobs    [run]: the list of its jobs does not come
  no_file    a path of the kit that does not come, or <path>@<ref>
  no_logs    'HTTP 404' or 'HTTP 502': no log comes, with that answer
  old_gh     true for a gh without --allow-escape-sequences, as 2.92.0
  on_launch  {workflow: [conclusion, ...]}: what each run started by hand
             comes to, null for one that never ends
  on_rerun   {'*': [{job: conclusion}, ...]}: what each new attempt gives
  down       true when GitHub does not answer
"""
import hashlib
import json
import os
import re
import subprocess
import sys
from urllib.parse import parse_qs, urlsplit

path = os.environ['FAKE_GH']
state = json.load(open(path))
args = sys.argv[1:]
with open(path + '.calls', 'a') as calls:
    calls.write(' '.join(args) + '\n')


def fail(message, code=1):
    print(message, file=sys.stderr)
    sys.exit(code)


def save():
    json.dump(state, open(path, 'w'))


def run_of(number):
    for run in state['runs']:
        if run['id'] == int(number):
            return run
    fail(f'gh: Not Found (HTTP 404): run {number}')


def shown(run):
    return {'id': run['id'], 'head_sha': run['head_sha'], 'event': run['event'],
            'display_title': run['title'], 'head_branch': 'release/r35', 'status': run['status'], 'conclusion': run['conclusion'],
            'created_at': run['created_at'], 'run_attempt': run['run_attempt'],
            'path': f".github/workflows/{run['workflow']}"}


def artifact(a):
    return {'id': a['id'], 'name': a['name'], 'expired': a.get('expired', False),
            'created_at': a['created_at'], 'workflow_run': {'id': a['run']}}


def answer(url):
    parts = urlsplit(url)
    query = {k: v[0] for k, v in parse_qs(parts.query).items()}
    where = re.fullmatch(r'/?repos/([^/]+/[^/]+)/(.*)', parts.path)
    if not where:
        fail(f'fake gh: {url}', 99)
    repo, rest = where.groups()
    if rest == 'actions/artifacts':
        return {'artifacts': [artifact(a) for a in state['artifacts']
                              if a['repo'] == repo and a['name'] == query['name']]}
    if m := re.fullmatch(r'actions/artifacts/(\d+)/zip', rest):
        return next(a['content'] for a in state['artifacts'] if a['id'] == int(m[1]))
    if m := re.fullmatch(r'actions/workflows/([\w.-]+)/runs', rest):
        return {'workflow_runs': [shown(r) for r in state['runs'] if r['repo'] == repo
                                  and r['workflow'] == m[1]
                                  and query.get('head_sha', r['head_sha']) == r['head_sha']
                                  and query.get('event', r['event']) == r['event']
                                  and query.get('status', r['conclusion']) == r['conclusion']]}
    if m := re.fullmatch(r'actions/runs/(\d+)', rest):
        return shown(run_of(m[1]))
    if m := re.fullmatch(r'actions/runs/(\d+)/artifacts', rest):
        return {'artifacts': [artifact(a) for a in state['artifacts'] if a['run'] == int(m[1])]}
    if m := re.fullmatch(r'check-runs/(\d+)/annotations', rest):
        job = next(j for j in state['jobs'] if j['id'] == int(m[1]))
        return [{'message': job['said']}] if job.get('said') else []
    if m := re.fullmatch(r'actions/runs/(\d+)/jobs', rest):
        if int(m[1]) in state.get('no_jobs', []):
            fail('gh: Bad Gateway (HTTP 502)')
        last = run_of(m[1])['run_attempt']
        return {'jobs': [{k: j.get(k) for k in ('id', 'name', 'conclusion', 'run_attempt', 'status', 'labels',
                                              'started_at', 'completed_at')}
                         for j in state['jobs'] if j['run'] == int(m[1])
                         and (query.get('filter') == 'all' or j['run_attempt'] == last)]}
    if m := re.fullmatch(r'actions/jobs/(\d+)', rest):
        job = next(j for j in state['jobs'] if j['id'] == int(m[1]))
        return {'id': job['id'], 'name': job['name'], 'conclusion': job['conclusion'],
                'run_id': job['run'], 'run_attempt': job['run_attempt']}
    if m := re.fullmatch(r'actions/jobs/(\d+)/logs', rest):
        if state.get('no_logs'):
            fail(f"gh: {state['no_logs']}")
        return next(j.get('log', '') for j in state['jobs'] if j['id'] == int(m[1]))
    if m := re.fullmatch(r'git/trees/(\w+)', rest):
        tree = state['trees'].get(m[1]) or fail('gh: Not Found (HTTP 404)')
        return {'truncated': m[1] in state.get('truncated', []), 'tree': [
            {'mode': '100644', 'type': 'blob', 'path': p,
             'sha': hashlib.sha1(c.encode()).hexdigest()} for p, c in tree.items()]}
    if m := re.fullmatch(r'contents/(.+)', rest):
        if state.get('no_file') in (m[1], f"{m[1]}@{query['ref']}"):
            fail('gh: Bad Gateway (HTTP 502)')
        tree = state['trees'].get(query['ref'], {})
        if m[1] not in tree:
            print('{"message":"Not Found"}')
            fail('gh: Not Found (HTTP 404)')
        return tree[m[1]]
    if m := re.fullmatch(r'commits/(.+)', rest):
        if m[1] not in state.get('refs', {}):
            print('{"message":"No commit found"}')
            fail('gh: No commit found (HTTP 422)')
        return {'sha': state['refs'][m[1]]}
    if m := re.fullmatch(r'compare/(\w+)\.\.\.(\w+)', rest):
        return {'status': state.get('compare', 'identical')}
    fail(f'fake gh: {url}', 99)


def option(name, default=None):
    return args[args.index(name) + 1] if name in args else default


if state.get('down'):
    fail('error connecting to api.github.com')
if state.get('old_gh') and '--allow-escape-sequences' in args:
    fail('unknown flag: --allow-escape-sequences\n\nUsage:  gh api <endpoint> [flags]')
if args[0] == 'api':
    url = next(a for i, a in enumerate(args[1:], 1)
               if not a.startswith('-') and args[i - 1] not in ('--jq', '-H'))
    body = answer(url)
    if isinstance(body, str):
        sys.stdout.write(body)
    elif option('--jq'):
        sys.stdout.write(subprocess.run(['jq', '-r', option('--jq')], input=json.dumps(body),
                                        text=True, check=True, stdout=subprocess.PIPE).stdout)
    else:
        print(json.dumps(body))
elif args[:2] == ['workflow', 'run']:
    name, repo = args[2], option('-R')
    fields = dict(args[i + 1].split('=', 1) for i, a in enumerate(args) if a == '-f')
    number = max([r['id'] for r in state['runs']], default=100) + 1
    comes = state.get('on_launch', {}).get(name, [])
    conclusion = comes.pop(0) if comes else 'success'
    state['runs'].append({
        'id': number, 'repo': repo, 'workflow': name, 'head_sha': state['refs'][option('--ref')],
        'event': 'workflow_dispatch', 'title': f"{name} Build {fields.get('libmpv_scripts_run') or fields.get('libs_run')} {fields.get('tags', '')} on the kit at {fields.get('kit_ref', '')}",
        'status': 'completed' if conclusion else 'in_progress', 'conclusion': conclusion,
        'created_at': state['now'], 'run_attempt': 1})
    for job in state.get('launch_jobs', {}).get(name, []):
        state['jobs'].append({**job, 'run': number, 'run_attempt': 1})
    if name == 'ci.yml' and fields.get('scope') == 'full':
        # What the changes gate of the kit uploads.
        tree = state['trees'][state['refs'][option('--ref')]]
        out = tree['.github/not-tested.txt'].split()
        lines = sorted(f'100644 blob {hashlib.sha1(c.encode()).hexdigest()}\t{p}\n' for p, c in tree.items() if p not in out)
        content = hashlib.sha256(''.join(lines).encode()).hexdigest()[:20]
        state['artifacts'].append({'id': number, 'repo': repo, 'run': number, 'created_at': state['now'],
                                   'name': f"ci-complete-{content}-{fields['libmpv_scripts_run']}", 'content': ''})
    save()
    print(f'https://github.com/{repo}/actions/runs/{number}')
elif args[:2] == ['run', 'rerun']:
    run = run_of(args[2])
    if run['status'] != 'completed':
        fail('This workflow is already running')
    run['run_attempt'] += 1
    red = [j for j in state['jobs'] if j['run'] == run['id'] and j['conclusion'] == 'failure'
           and j['run_attempt'] == run['run_attempt'] - 1]
    again = state.get('on_rerun', {}).get('*', [])
    gives = again.pop(0) if again else {}
    run['conclusion'] = 'success'
    for job in red:
        conclusion = gives.get(job['name'], 'success')
        if conclusion != 'success':
            run['conclusion'] = conclusion
        state['jobs'].append({**job, 'id': job['id'] + 1000 * run['run_attempt'],
                              'conclusion': conclusion, 'run_attempt': run['run_attempt']})
    save()
else:
    fail(f'fake gh: {args}', 99)
