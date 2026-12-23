"""sink.py PORT PTYLINK: reads and forgets what comes over TCP and over a pty (a serial port for Wine), for wine-test-load.sh"""
import os, pty, socket, sys, threading, tty

m, s = pty.openpty()
tty.setraw(s)
if os.path.lexists(sys.argv[2]):
    os.unlink(sys.argv[2])
os.symlink(os.ttyname(s), sys.argv[2])


def drain(read):
    while read(65536):
        pass


threading.Thread(target=drain, args=(lambda n: os.read(m, n),), daemon=True).start()
l = socket.create_server(("127.0.0.1", int(sys.argv[1])))
while True:
    c, _ = l.accept()
    threading.Thread(target=drain, args=(c.recv,), daemon=True).start()
