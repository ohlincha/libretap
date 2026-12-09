Done (2026-12-09): Tick 0.9.6 / LibreTap 0.1.21 released (tag v0.1.21). Network recording proven on real Windows 10 (VM):
  Harry's HTTP program started from Tick 35/35, attached 154/154, found by the new Network finder 29/29 (from discovery);
  vendor built-in OpenSSL 1.0.1 TLS via a test client: decrypted requests+answers identical both ways, plain HTTP too.
  Fixes: delay-import Winsock, overlapped/IOCP receives, Tick refuses itself, no pipes as devices, source-id dedupe.
  Wine suites pass (make test, netusb, tls, serial, autofind, safety).
In progress: -
Blocked: XP VM (in use by the Sally session) and caesium (no route) not run for 0.9.6.
Next: run 0.9.6 on XP VM + caesium; real-instrument TLS capture (vendor program's own traffic needs its licence/real
  device); Find out misses short-lived connections (recommends other programs instead).
