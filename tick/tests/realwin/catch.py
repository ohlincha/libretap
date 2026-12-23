"""Receives what nput.exe sends.  Usage: python3 -I catch.py PORT OUTDIR SECONDS [VM]
A name ending in .shot takes a picture of the VirtualBox machine VM instead; the name "done" ends it."""
import os, socket, subprocess, sys, time
port, out, end = int(sys.argv[1]), os.path.realpath(sys.argv[2]), time.time() + float(sys.argv[3])
srv = socket.create_server(("127.0.0.1", port))
srv.settimeout(1)
while time.time() < end:
    try:
        c, _ = srv.accept()
    except TimeoutError:
        continue
    with c:
        c.settimeout(20)
        try:
            f = c.makefile("rb")
            name = f.readline(400).decode("latin1").strip().replace("\\", "/")
            size = int(f.readline(20))
            data = f.read(size)
            to = os.path.realpath(os.path.join(out, name))
            if len(data) != size or not to.startswith(out + "/"):
                continue
            if name.endswith(".shot") and len(sys.argv) > 4:
                subprocess.run(["VBoxManage", "controlvm", sys.argv[4], "screenshotpng", to[:-5] + ".png"], capture_output=True, timeout=20)
            else:
                os.makedirs(os.path.dirname(to), exist_ok=True)
                with open(to, "wb") as g:
                    g.write(data)
            c.sendall(b"k")
        except (OSError, ValueError, subprocess.TimeoutExpired):
            continue
    if name == "done":
        break
