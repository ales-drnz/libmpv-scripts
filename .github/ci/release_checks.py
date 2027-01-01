#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.
"""Every check a release needs, from one command: starts what is missing,
follows it, starts again what a machine broke, and asks release_gate.sh.

  release_checks.py <Build run id> <kit commit> [--ref <kit branch>]
      [--scripts-ref <branch>] [--status] [--no-launch]
  release_checks.py --explain <job id> "<why>"

The checks are the ones release_gate.sh asks for, on that Build and that
commit of the kit. A run that is green or still going is taken as it is, so
the command can be stopped and called again. --ref is the branch the kit
commit is the head of: GitHub starts a run on a branch, not on a commit.
--scripts-ref is the branch here whose workflow checks the kit, the one of
the Build by default.
--status says where things are and leaves, --no-launch follows without
starting anything.

The checks start once the Build has collected its libraries (COLLECT), while
its verification goes on. The Build has to end green all the same: the gate
is asked only then, and refuses without it. The workflows of the kit wait for
a green Build when the kit to release still asks for one.

The runs with the longest Mac jobs start first, by the times of their last
green runs, and the next with Mac jobs once the long ones of those before have
a place: five Macs serve both repositories, GitHub does not keep the order of
a queue, and a long job that starts last ends the round.

The reds of the Build come first, of every attempt: nothing starts before each
is explained, and one that comes later stops the command like any other. A red
is read from its log. The ones of a machine have a line that only our scripts
or the runner print, when what failed never reached our code; they are few,
and are named in MACHINE. A run whose reds are all of a machine runs its
failed jobs again, once or twice, and each is written in the
register of reds. Everything else is a test until somebody has read it: the
command stops at once, with the log saved, and never runs it again.
--explain writes the reason in the register, after which gh run rerun is
yours to call. The gate refuses a release with a red the register does not
explain.

Exit 0 when the gate says yes; 1 for a red of ours or a no of the gate; 2
for a wrong call; 3 when a machine failed too many times, or when --status
or --no-launch leaves something undone; 4 when GitHub did not answer for a
quarter of an hour.

Reads the login of gh, GITHUB_REPOSITORY, KIT_REPO, RELEASE_REDS as the gate
does, RELEASE_POLL (60), the seconds between two looks, and RELEASE_HOLD (600),
the seconds a run is held at most for the Mac jobs of another.
"""
import argparse
import datetime
import fcntl
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = os.environ.get('GITHUB_REPOSITORY', 'ales-drnz/libmpv-scripts')
KIT = os.environ.get('KIT_REPO', 'ales-drnz/mpv_audio_kit')
STATE = Path(os.environ.get('XDG_STATE_HOME', Path.home() / '.local/state')) / 'mak-release'
REDS = Path(os.environ.get('RELEASE_REDS', STATE / 'reds.tsv'))
POLL = float(os.environ.get('RELEASE_POLL', '60'))
PATIENCE = float(os.environ.get('RELEASE_PATIENCE', '900'))
HOLD = float(os.environ.get('RELEASE_HOLD', '600'))
LONG = 10  # minutes of a Mac job that others wait for
COLLECT = 'Collect release'
SYSTEMS = ('tvos', 'tizen-emulator', 'webos-headless', 'ohos-emulator')

# <cause>: <times a job may run again for it>, <what its log says>. Only a
# line the log marks as an error counts, and never beside a test.
MACHINE = {
    'redroid': (1, r'Android did not stay up in three starts'),
    'carplay': (1, r'the simulator of CarPlay did not open'),
    'download': (2, r'did not download in three tries'),
    'apt': (2, r'apt-get \w+ failed three times'),
    'runner': (2, r'The runner has received a shutdown signal|The hosted runner lost communication'),
    'actions': (2, r'Failed to (download|resolve) (action|archive)|Unable to download actions'),
}
# A log with one of these ran something of ours that failed.
TEST = re.compile(r'\[E\]|Some tests failed|^FAIL |RESULT FAIL|AddressSanitizer:|Unable to locate package', re.M)


class Down(Exception):
    """GitHub does not answer."""


def leave(code, text):
    print(text, file=sys.stderr)
    sys.exit(code)


def say(text):
    print(f'{datetime.datetime.now():%H:%M} {text}', flush=True)


def gh(*args):
    done = subprocess.run(['gh', *args], text=True, capture_output=True, errors='replace')
    if done.returncode:
        if re.search(r'HTTP 4\d\d|already running|cannot be rerun', done.stderr):
            leave(2, f'gh {" ".join(args)}: {done.stderr.strip()}')
        raise Down(done.stderr.strip())
    return done.stdout


def api(path):
    return json.loads(gh('api', path))


def log_of(repo, job):
    """The log of a job, and what GitHub said when there is none to read: a
    red without a log is nobody's until it is read."""
    # The older gh, 2.92.0 for one, has no such flag, and leaves the escapes.
    for flag in (['--allow-escape-sequences'], []):
        done = subprocess.run(['gh', 'api', *flag, f'repos/{repo}/actions/jobs/{job}/logs'],
                              text=True, capture_output=True, errors='replace')
        if 'unknown flag' not in done.stderr:
            break
    if done.returncode == 0:
        return done.stdout, ''
    said = done.stderr.strip()
    if not re.search(r'HTTP 4\d\d', said):
        raise Down(f'the log of job {job}: {said}')
    return '', said


def classify(log):
    """The cause of a red that is a machine's, or None."""
    lines = re.sub(r'^\S+Z ', '', log, flags=re.M)
    if TEST.search(lines):
        return None
    errors = '\n'.join(re.findall(r'^##\[error\](.*)', lines, re.M))
    return next((cause for cause, (_, line) in MACHINE.items() if re.search(line, errors)), None)


# The register of reds, which release_gate.sh reads: <job> <kind> <why>
# <repository, run and name> <date>.
def register(job, kind, why, where):
    REDS.parent.mkdir(parents=True, exist_ok=True)
    with REDS.open('a') as reds:
        print(job, kind, ' '.join(why.split()), where, datetime.date.today(), sep='\t', file=reds)


def registered():
    return [line.split('\t') for line in REDS.read_text().splitlines()] if REDS.exists() else []


def explain(job, why):
    if len(why) < 20:
        leave(2, 'Say what failed and why it does not hold back a release.')
    for repo in (REPO, KIT):
        done = subprocess.run(['gh', 'api', f'repos/{repo}/actions/jobs/{job}'], text=True, capture_output=True)
        if done.returncode == 0:
            break
    else:
        leave(2, f'No job {job} in {REPO} nor in {KIT}.')
    found = json.loads(done.stdout)
    if found['conclusion'] in ('success', 'skipped', None):
        leave(2, f"{found['name']} is no red ({found['conclusion']}).")
    register(job, 'test', why, f"{repo} {found['run_id']} {found['name']}")
    print(f"Written: {found['name']}, run {found['run_id']} of {repo}.")
    return 0


class Release:
    def __init__(self, args):
        self.build, self.kit, self.ref = args.build, args.kit, args.ref
        source = api(f'repos/{REPO}/actions/runs/{self.build}')
        self.branch, self.source = source['head_branch'], source['head_sha']
        self.workflows = args.scripts_ref or self.branch
        behind = api(f'repos/{KIT}/compare/main...{self.kit}')['status']
        if behind not in ('identical', 'ahead'):
            leave(2, f'main of the kit cannot move forward to {self.kit[:8]} ({behind}).')
        self.dir = STATE / f'{self.build}-{self.kit[:8]}'
        (self.dir / 'content').mkdir(parents=True, exist_ok=True)
        self.lock = (self.dir / 'lock').open('w')
        try:
            fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            leave(2, 'This release is already followed by another call.')
        self.saved = self.dir / 'runs.json'
        self.runs = json.loads(self.saved.read_text()) if self.saved.exists() else {}
        self.built = self.collected = False
        self.kit_early = None
        self.macs, self.placed, self.since = {}, set(), {}

    def same(self, commit):
        """Whether a commit of the kit has the content to release."""
        return commit == self.kit or self.content(commit) == self.content(self.kit)

    def content(self, commit):
        script = f'kit_repo={KIT}; source "{HERE}/kit_content.sh"; kit_content {commit}'
        return subprocess.run(['bash', '-c', script], text=True, check=True, stdout=subprocess.PIPE,
                              env={**os.environ, 'KIT_CONTENT_CACHE': str(self.dir / 'content')}).stdout.strip()

    @staticmethod
    def newest(repo, workflow, wanted, query=''):
        runs = api(f'repos/{repo}/actions/workflows/{workflow}/runs?per_page=100{query}')['workflow_runs']
        for run in sorted(runs, key=lambda run: -run['id']):
            if run['event'] in ('push', 'workflow_dispatch') and wanted(run):
                return run['id']
        return None

    def of_build(self, run):
        return re.search(rf'Build {self.build}\b', run['display_title'])

    # What the release needs: a name, its repository, what finds its run and
    # what starts one (the workflow, the branch, the inputs and the commit
    # that branch must be at). The gate decides whether a run counts.
    def needs(self):
        def checks():
            return self.newest(REPO, 'checks.yml', lambda run: True, f'&head_sha={self.source}')

        def check():
            def wanted(run):
                kit = re.search(r'on the kit at (\w{40})', run['display_title'])
                return self.of_build(run) and '[full check]' in run['display_title'] and kit and self.same(kit[1])
            return self.newest(REPO, 'check-mpv-audio-kit.yml', wanted)

        def complete_ci():
            name = f'ci-complete-{self.content(self.kit)[:20]}-{self.build}'
            left = api(f'repos/{KIT}/actions/artifacts?name={name}&per_page=100')['artifacts']
            for run in sorted({a['workflow_run']['id'] for a in left if not a['expired']}, reverse=True):
                if api(f'repos/{KIT}/actions/runs/{run}')['event'] in ('push', 'workflow_dispatch'):
                    return run
            return None

        def system(name):
            return lambda: self.newest(KIT, f'{name}.yml', lambda run: self.of_build(run) and self.same(run['head_sha']),
                                       '&event=workflow_dispatch')

        on_build = f'libmpv_scripts_run={self.build}'
        yield 'Checks', REPO, checks, ('checks.yml', self.branch, [], self.source)
        yield 'Check mpv_audio_kit', REPO, check, ('check-mpv-audio-kit.yml', self.workflows, [
            f'libs_run={self.build}', f'kit_ref={self.kit}', 'tags=[full check]'], None)
        yield 'CI of the kit', KIT, complete_ci, ('ci.yml', self.ref, [on_build, 'scope=full'], self.kit)
        for name in SYSTEMS:
            yield name, KIT, system(name), (f'{name}.yml', self.ref, [on_build], self.kit)

    def light_ci(self):
        """The CI on the commit itself, when the complete one ran on another
        with the same content: it covers the documents."""
        return ('CI of the kit on this commit', KIT,
                lambda: self.newest(KIT, 'ci.yml', lambda run: True, f'&head_sha={self.kit}'),
                ('ci.yml', self.ref, [f'libmpv_scripts_run={self.build}', 'scope=auto'], self.kit))

    def keep(self, name, run):
        self.runs[name] = run
        self.saved.write_text(json.dumps(self.runs))

    def start(self, name, repo, how):
        workflow, ref, fields, head = how
        if not ref:
            leave(2, f'{name} has to start: give --ref, the branch whose head is {self.kit[:8]}.')
        if head:
            now = api(f'repos/{repo}/commits/{ref}')['sha']
            if now != head:
                leave(2, f'{name}: {ref} is at {now[:8]}, not at {head[:8]}: not started.')
        out = gh('workflow', 'run', workflow, '-R', repo, '--ref', ref,
                 *(part for field in fields for part in ('-f', field)))
        found = re.search(r'/actions/runs/(\d+)', out)
        if not found:
            leave(2, f'{name}: started, and gh does not say which run it is. Update gh, then call this again.')
        self.keep(name, int(found[1]))
        say(f'{name}: started, https://github.com/{repo}/actions/runs/{found[1]}')

    @staticmethod
    def hung(repo, job):
        """Whether a job reached its time limit, which GitHub calls cancelled."""
        return job['conclusion'] == 'cancelled' and any(
            'exceeded the maximum execution time' in note['message']
            for note in api(f"repos/{repo}/check-runs/{job['id']}/annotations"))

    @staticmethod
    def jobs(repo, run, attempts='latest'):
        jobs, page = [], 1
        while len(jobs) == 100 * (page - 1):
            jobs += api(f'repos/{repo}/actions/runs/{run}/jobs?filter={attempts}&per_page=100&page={page}')['jobs']
            page += 1
        return jobs

    def reds(self, name, repo, run, attempts='latest'):
        """The red jobs of a run, all of them in the register: leaves on one
        that is neither a machine's nor explained."""
        red = [job for job in self.jobs(repo, run, attempts)
               if (job['conclusion'] in ('failure', 'timed_out') or self.hung(repo, job))
               and 'Flutter latest' not in job['name']]
        # The Summary of the check is red because another job is: last.
        red.sort(key=lambda job: job['name'] == 'Summary')
        known = {line[0] for line in registered()}
        for job in red:
            where = f"{repo} {run} {job['name']}"
            if str(job['id']) in known:
                continue
            if job['name'] == 'Summary' and len(red) > 1:
                register(job['id'], 'machine', 'red for the other jobs of its run', where)
                continue
            log, unread = log_of(repo, job['id'])
            cause = classify(log)
            if cause:
                register(job['id'], 'machine', cause, where)
                say(f"{name}: {job['name']} is red for the machine ({cause})")
                continue
            kept = self.dir / f"red-{job['id']}.log"
            if not unread:
                kept.write_text(log)
            said = re.findall(r'##\[error\].*|FAIL .*|.*\[E\].*', log)[:8]
            leave(1, '\n'.join([
                f"{name}: {job['name']} is red, https://github.com/{repo}/actions/runs/{run}/job/{job['id']}",
                *(f'  {line}' for line in said),
                f'Its log could not be read ({unread}).' if unread else f'Its log is {kept}.',
                'What was started goes on. Once it is understood:',
                f"  .github/ci/release_checks.py --explain {job['id']} \"<why>\""]))
        return red

    def again(self, name, repo, run, red):
        """Runs the failed jobs of a run again, when a machine failed them."""
        known = registered()
        for job in red:
            where = f"{repo} {run} {job['name']}"
            kind, cause = next(line[1:3] for line in known if line[0] == str(job['id']))
            if kind != 'machine':
                leave(1, f"{name}: {job['name']} is explained ({cause}). To try it again: "
                         f'gh run rerun {run} -R {repo} --failed')
            times = sum(line[1:4] == ['machine', cause, where] for line in known)
            if times > MACHINE.get(cause, (2,))[0]:
                leave(3, f"{name}: {job['name']} failed {times} times for the machine ({cause}): no accident any more.")
        gh('run', 'rerun', str(run), '-R', repo, '--failed')
        say(f'{name}: its failed jobs run again')

    def look(self, need, launch):
        name, repo, find, how = need
        # A run newer than the one started here wins, as in the gate.
        run = max(filter(None, (self.runs.get(name), find())), default=None)
        if run is None:
            return 'missing'
        if self.runs.get(name) != run:
            self.keep(name, run)
            say(f'{name}: https://github.com/{repo}/actions/runs/{run}')
        now = api(f'repos/{repo}/actions/runs/{run}')
        if now['conclusion'] == 'success':
            return 'green'
        red = self.reds(name, repo, run)
        if now['status'] != 'completed':
            return 'running'
        if not red:
            leave(1, f"{name} ended without a red job ({now['conclusion']}): https://github.com/{repo}/actions/runs/{run}")
        if not launch:
            return 'red for the machine'
        self.again(name, repo, run, red)
        return 'running'

    def look_build(self):
        """Whether the Build ended green, and whether its libraries are there."""
        if self.built:
            return 'green'
        now = api(f'repos/{REPO}/actions/runs/{self.build}')
        # The gate asks for every red of the Build: better now than after two
        # hours of checks.
        self.reds('Build', REPO, self.build, 'all')
        if now['conclusion'] == 'success':
            self.built = self.collected = True
            return 'green'
        if now['status'] == 'completed':
            leave(2, f"Build {self.build} is not green ({now['conclusion']}).")
        self.collected = any(job['name'] == COLLECT and job['conclusion'] == 'success'
                             for job in self.jobs(REPO, self.build))
        return 'running'

    def takes(self, repo):
        """Whether the workflows of a repository take the libraries now: the
        ones of the kit refuse a Build that has not ended, until the kit's
        own action knows of COLLECT."""
        if self.built or not self.collected or repo != KIT:
            return self.collected
        if self.kit_early is None:
            action = gh('api', f'repos/{KIT}/contents/.github/actions/libmpv-from-run/action.yml?ref={self.kit}',
                        '-H', 'Accept: application/vnd.github.raw')
            self.kit_early = COLLECT in action
        return self.kit_early

    def mac_minutes(self, need):
        """{name: minutes} of the Mac jobs of a workflow, the longest of its
        last five green runs; None when it never was green."""
        _, repo, _, (workflow, *_) = need
        if workflow not in self.macs:
            runs = api(f'repos/{repo}/actions/workflows/{workflow}/runs?status=success&per_page=5')['workflow_runs']
            took = {}
            for run in runs:
                for job in self.jobs(repo, run['id']):
                    if self.on_mac(job) and job['conclusion'] == 'success':
                        start, end = (datetime.datetime.fromisoformat(job[at]) for at in ('started_at', 'completed_at'))
                        took[job['name']] = max(took.get(job['name'], 0), (end - start).total_seconds() / 60)
            self.macs[workflow] = took if runs else None
        return self.macs[workflow]

    def longest(self, need):
        minutes = self.mac_minutes(need)
        return float('inf') if minutes is None else max(minutes.values(), default=0)

    @staticmethod
    def on_mac(job):
        return any('macos' in label for label in job['labels'] or [])

    def has_places(self, need):
        """Whether the long Mac jobs of a run have started. A job that waits
        for another of its run is not listed yet: the names come from the
        runs before. Of a workflow never green, any Mac job will do."""
        name, repo, _, _ = need
        run = self.runs.get(name)
        if not run or run in self.placed:
            return True
        minutes = self.mac_minutes(need)
        begun = {job['name'] for job in self.jobs(repo, run)
                 if self.on_mac(job) and job['status'] in ('in_progress', 'completed')}
        placed = bool(begun) if minutes is None else {job for job, took in minutes.items() if took >= LONG} <= begun
        waited = time.monotonic() - self.since.setdefault(run, time.monotonic())
        if placed or waited >= HOLD or api(f'repos/{repo}/actions/runs/{run}')['status'] == 'completed':
            self.placed.add(run)
            return True
        return False

    def start_in_order(self, missing, needs):
        """Starts the missing runs, the longest Mac job first."""
        states, hold = {}, False
        for need in sorted(missing, key=self.longest, reverse=True):
            name, repo, _, how = need
            if self.longest(need):
                # Held once, it holds the shorter ones too.
                hold = hold or not all([self.has_places(other) for other in needs])
                if hold:
                    states[name] = 'held'
                    continue
            self.start(name, repo, how)
            states[name] = 'running'
        return states

    def round(self, launch):
        build = self.look_build()
        needs = list(self.needs())
        states = {'Build': build, **{need[0]: self.look(need, launch) for need in needs}}
        if launch:
            missing = [need for need in needs if states[need[0]] == 'missing' and self.takes(need[1])]
            states |= self.start_in_order(missing, needs)
        ci = self.runs.get('CI of the kit')
        if ci and api(f'repos/{KIT}/actions/runs/{ci}')['head_sha'] != self.kit:
            # Started earlier, it would run everything over again.
            light = self.light_ci()
            states[light[0]] = self.look(light, launch)
            if launch and states[light[0]] == 'missing' and states['CI of the kit'] == 'green':
                self.start(light[0], light[1], light[3])
                states[light[0]] = 'running'
        return states


def follow(args):
    release = said = down = None
    began = time.monotonic()
    launch = not (args.status or args.no_launch)
    while True:
        try:
            if not release:
                release = Release(args)
            states = release.round(launch)
            down = None
        except (Down, json.JSONDecodeError) as error:
            down = down or time.monotonic()
            if time.monotonic() - down >= PATIENCE:
                leave(4, f'GitHub does not answer: {error}')
            time.sleep(POLL)
            continue
        if states != said:
            say(f'after {int((time.monotonic() - began) / 60)} min: ' +
                ', '.join(f'{name} {state}' for name, state in states.items()))
            said = states
        if all(state == 'green' for state in states.values()):
            gate = ['bash', str(HERE / 'release_gate.sh'), str(release.build), release.kit]
            return subprocess.run(gate).returncode
        if args.status or (not launch and 'running' not in states.values()):
            return 3
        time.sleep(POLL)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('build', nargs='?', type=int)
    parser.add_argument('kit', nargs='?')
    parser.add_argument('--ref', default='')
    parser.add_argument('--scripts-ref', default='')
    parser.add_argument('--status', action='store_true')
    parser.add_argument('--no-launch', action='store_true')
    parser.add_argument('--explain', nargs=2, metavar=('JOB', 'WHY'))
    args = parser.parse_args()
    if args.explain:
        return explain(*args.explain)
    if not args.build or not re.fullmatch(r'[0-9a-f]{40}', args.kit or ''):
        parser.error('a Build and a kit commit, all 40 characters')
    return follow(args)


if __name__ == '__main__':
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        print('Stopped: the runs go on, and the same command takes them up again.', file=sys.stderr)
        sys.exit(130)
