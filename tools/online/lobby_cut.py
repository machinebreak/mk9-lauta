#!/usr/bin/env python3
"""A network that forgets quiet links (mk9-lauta, 2026-12-23), for the lobby's connection (docs/online/lobby.md).

A proxy to the test lobby whose links go silent, not closed, 20 seconds after they open; and the list of rooms as the
others see it, each time it changes.

    python tools/online/lobby_cut.py <seconds>       (the local lobby on 8791; the game goes through 8792:
                                                      --mk9_lobby_url=ws://127.0.0.1:8792/lobby?game=mk9pc)
"""
import asyncio
import base64
import json
import os
import struct
import sys
import time

T0 = time.time(); END = float(sys.argv[1])
async def pipe(r, w, dead, count):
    try:
        while True:
            d = await r.read(65536)
            if not d: break
            if time.time() > dead: await asyncio.sleep(3600)
            w.write(d); await w.drain()
    except OSError: pass
    w.close()
async def link(r, w):
    print(f'{time.time()-T0:5.1f} a link through the proxy', flush=True)
    r2, w2 = await asyncio.open_connection('127.0.0.1', 8791)
    dead = time.time() + 20
    await asyncio.gather(pipe(r, w2, dead, 0), pipe(r2, w, dead, 1))
async def watch():
    r, w = await asyncio.open_connection('127.0.0.1', 8791)
    w.write(b'GET /lobby?game=mk9pc HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ' + base64.b64encode(os.urandom(16)) + b'\r\nSec-WebSocket-Version: 13\r\n\r\n')
    await r.readuntil(b'\r\n\r\n')
    def send(m):
        d = json.dumps(m).encode(); k = os.urandom(4)
        w.write(struct.pack('!BB', 0x81, 0x80 | len(d)) + k + bytes(b ^ k[i & 3] for i, b in enumerate(d)))
    send({'t': 'hello', 'v': 2, 'sub': True, 'name': 'Mirador'})
    was = None
    while True:
        h = await r.readexactly(2); n = h[1] & 127
        if n == 126: n = struct.unpack('!H', await r.readexactly(2))[0]
        m = json.loads(await r.readexactly(n))
        if 'rooms' in m:
            now = [(x['room'], x['host'], x['status']) for x in m['rooms']]
            if now != was: print(f'{time.time()-T0:5.1f} the list: {now}', flush=True)
            was = now
async def main():
    await asyncio.start_server(link, '127.0.0.1', 8792)
    try: await asyncio.wait_for(watch(), END)
    except asyncio.TimeoutError: pass
asyncio.run(main())
