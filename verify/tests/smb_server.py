#!/usr/bin/env python3
# Copyright © 2026 & onwards, Alessandro Di Ronza <ales.drnz@gmail.com>.
# All rights reserved.
# Use of this source code is governed by BSD 3-Clause license that can be found in the LICENSE file.

"""
impacket's SMB2 server for network_test.sh: share SHARE, read only, user u
with password p, NTLM as libsmb2.c asks for. impacket also lets in a URL
with no password, as an anonymous login. It listens on a free port of
127.0.0.1 and prints "ready <port>".

A read at the end of a file gets the error reply Windows and Samba send.
impacket sends an empty read reply with STATUS_END_OF_FILE, which libsmb2
cannot parse, so the stream would end with an I/O error instead.

With a second argument it is a hostile server: its reply to the
FileAllInformation of an open says that many bytes of file name in a reply
that has none, or carries no data at all (nodata).

Usage: smb_server.py <share dir> [<bytes of name>|nodata]
"""
import struct
import sys

from impacket import smb3structs as smb2
from impacket import smbserver
from impacket.nt_errors import STATUS_END_OF_FILE
from impacket.ntlm import compute_lmhash, compute_nthash

server = smbserver.SimpleSMBServer(listenAddress='127.0.0.1', listenPort=0)
server.addShare('SHARE', sys.argv[1], '', readOnly='yes')
server.setSMB2Support(True)
server.addCredential('u', 0, compute_lmhash('p'), compute_nthash('p'))
server.setSMBChallenge('')


def read(conn, smb_server, packet):
    replies, files, status = impacket_read(conn, smb_server, packet)
    if status == STATUS_END_OF_FILE:
        replies = [smb2.SMB2Error()]
    return replies, files, status


FILE_ALL_INFORMATION = 18
lie = sys.argv[2] if len(sys.argv) > 2 else None


def query_info(conn, smb_server, packet):
    replies, files, status = impacket_query_info(conn, smb_server, packet)
    query = smb2.SMB2QueryInfo(packet['Data'])
    if lie and query['FileInfoClass'] == FILE_ALL_INFORMATION:
        reply = replies[0]
        if lie == 'nodata':
            data = b''
        else:
            data = reply['Buffer']
            data = data.getData() if hasattr(data, 'getData') else bytes(data)
            data = data[:100].ljust(100, b'\0')
            data = data[:96] + struct.pack('<I', int(lie, 0))
        reply['Buffer'] = data
        reply['OutputBufferLength'] = len(data)
        print('lied', lie, flush=True)
    return replies, files, status


impacket_query_info = server.getServer().hookSmb2Command(smb2.SMB2_QUERY_INFO, query_info)
impacket_read = server.getServer().hookSmb2Command(smb2.SMB2_READ, read)
print('ready', server.getServer().server_address[1], flush=True)
server.start()
