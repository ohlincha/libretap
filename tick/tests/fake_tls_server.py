"""A local TLS server for Tick's TLS listener test (tests/wine-test-tls.sh): answers each line
"TICK-TLS-HELLO <i>" with "TICK-TLS-REPLY <i>", and any other line with "TICK-TLS-LEN <bytes>".
Allows TLS 1.0 and old ciphers, as OpenSSL 1.0.x clients and old instruments use them.
Usage: python3 -I fake_tls_server.py PORT CERT KEY SECONDS"""
import socket
import ssl
import sys
import threading
import time


def serve(c):
    try:
        buf = b""
        while True:
            d = c.recv(65536)
            if not d:
                return
            buf += d
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                if line.startswith(b"TICK-TLS-HELLO "):
                    c.sendall(b"TICK-TLS-REPLY " + line[15:] + b"\n")
                else:
                    c.sendall(b"TICK-TLS-LEN %d\n" % (len(line) + 1))
    except (OSError, ssl.SSLError) as e:
        print("connection ended:", e, flush=True)
    finally:
        c.close()


def main(port, cert, key, seconds):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    try:
        ctx.minimum_version = ssl.TLSVersion.TLSv1
        ctx.set_ciphers("DEFAULT:@SECLEVEL=0")
    except (ValueError, ssl.SSLError):
        pass
    ctx.load_cert_chain(cert, key)
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", int(port)))
    s.listen(4)
    s.settimeout(0.5)
    print("TLS test server on 127.0.0.1:%s" % port, flush=True)
    end = time.time() + float(seconds)
    while time.time() < end:
        try:
            c, _ = s.accept()
        except socket.timeout:
            continue
        try:
            t = ctx.wrap_socket(c, server_side=True)
        except (OSError, ssl.SSLError) as e:
            print("handshake failed:", e, flush=True)
            c.close()
            continue
        print("handshake:", t.version(), t.cipher()[0], flush=True)
        threading.Thread(target=serve, args=(t,), daemon=True).start()


if __name__ == "__main__":
    main(*sys.argv[1:5])
