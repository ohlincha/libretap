"""Answers every chunk with three times its bytes; keeps what each connection received and sent.
Usage: python3 -I fake_bulk_server.py PORT SECONDS OUTDIR   (OUTDIR/N.in = from the program, N.out = to it)
After a chunk that starts with HOLD it reads nothing for 3 s."""
import socket, sys, time
srv = socket.create_server(("127.0.0.1", int(sys.argv[1])))
srv.settimeout(1)
end, n = time.time() + float(sys.argv[2]), 0
while time.time() < end:
    try:
        c, _ = srv.accept()
    except TimeoutError:
        continue
    n += 1
    with c, open("%s/%d.in" % (sys.argv[3], n), "wb") as fi, open("%s/%d.out" % (sys.argv[3], n), "wb") as fo:
        while True:
            try:
                d = c.recv(65536)
                if not d:
                    break
                fi.write(d)
                c.sendall(bytes(b ^ 0x55 for b in d) * 3)
                fo.write(bytes(b ^ 0x55 for b in d) * 3)
                if d.startswith(b"HOLD"):
                    time.sleep(3)
            except OSError:
                break
