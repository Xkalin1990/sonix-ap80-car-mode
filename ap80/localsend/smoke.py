#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test packaged executable, including the on-device IPC contract."""
import hashlib, json, os, pathlib, ssl, subprocess, sys, tempfile, threading, time, urllib.request
from urllib.error import HTTPError
def wait_for(fn, timeout=12):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        try:
            got = fn()
            if got:
                return got
        except (OSError, ValueError):
            pass
        time.sleep(.1)
    raise RuntimeError("Timed out")
with tempfile.TemporaryDirectory() as tmp:
    root = pathlib.Path(tmp) / "card"
    state = pathlib.Path(tmp) / "ipc"
    root.mkdir(); state.mkdir()
    proc = subprocess.Popen(sys.argv[1:] + ["-root", str(root), "-destination", "Music/Incoming",
                            "-state", str(state), "-ip", "127.0.0.1", "-pin=true"],
                            env=dict(os.environ,GOMAXPROCS="1",GOGC="40",GOMEMLIMIT="10MiB"))
    try:
        tls = ssl._create_unverified_context()
        base = "https://127.0.0.1:53317/api/localsend/v2/"
        def req(endpoint, data=None):
            try:
                with urllib.request.urlopen(urllib.request.Request(base + endpoint, data=data,
                        headers={"Content-Type": "application/json"}), context=tls, timeout=20) as resp:
                    return resp.status, resp.read()
            except HTTPError as exc:
                return exc.code, exc.read()
        online = wait_for(lambda: req("info")[0] == 200, 30)
        ready = (state/"status").read_text().splitlines()
        pin = ready[2]; assert len(pin) == 6
        data = b"synthetic file transfer test\0"*100000
        metadata = {"info":{"alias":"Test sender","version":"2.0","protocol":"https"},
                    "files":{"a":{"id":"a","fileName":"test/fixture.flac","size":len(data),
                                   "sha256":hashlib.sha256(data).hexdigest()}}}
        reply = []
        th = threading.Thread(target=lambda:reply.append(req("prepare-upload?pin="+pin,
                                           json.dumps(metadata).encode())))
        th.start()
        def pending():
            lines = (state/"status").read_text().splitlines()
            return lines if lines[0] == "pending" else None
        pending_state = wait_for(pending)
        (state/"decision.tmp").write_text(pending_state[1]+" accept\n")
        (state/"decision.tmp").rename(state/"decision")
        th.join(25); assert reply and reply[0][0]==200, reply
        token=json.loads(reply[0][1])
        code,_=req("upload?sessionId="+token["sessionId"]+"&fileId=a&token="+token["files"]["a"],data)
        assert code==200,code
        assert (root/"Music/Incoming/test/fixture.flac").read_bytes()==data
        assert not list(root.rglob("*.part"))
        print("Packaged receiver HTTPS transfer and folder/approval IPC passed")
    finally:
        proc.terminate()
        try: proc.wait(8)
        except subprocess.TimeoutExpired: proc.kill(); proc.wait()
    assert proc.returncode==0,proc.returncode
