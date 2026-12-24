"""MP15-11: which pairs of home routers the game gets through. See CMakeLists.txt for how to run it.

Every pair is two processes of nat_test, this script as the lobby between them, and the library's small
STUN server. All of it on loopback addresses."""
import queue, subprocess, sys, threading, time

EXE, STUN = sys.argv[1], sys.argv[2]
ONE = sys.argv[3:5]                        # two kinds: only this pair, with the library's own log in *.log
KINDS = ['none', 'open', 'address', 'port', 'symmetric']
FREE = {'port': {'symmetric'}, 'symmetric': {'port', 'symmetric'}}     # no way without a relay


class Pc:
    def __init__(self, role, n, kind, lan=None):
        own = f'127.0.100.{n}' if kind == 'none' else f'127.0.{lan or n}.{n}'
        router = '-' if kind == 'none' else f'127.0.100.{100 + (lan or n)}'
        self.p = subprocess.Popen([EXE, role, own, router, kind, '127.0.100.1:3478'] + (['loud'] if ONE else []),
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                  stderr=open(role + '.log', 'w') if ONE else subprocess.DEVNULL)
        self.lines = queue.Queue()
        def read():
            for x in self.p.stdout:
                if ONE:
                    print(role, x[:70].rstrip())
                self.lines.put(x.split())
        threading.Thread(target=read, daemon=True).start()

    def take(self):
        while True:
            try:
                yield self.lines.get_nowait()
            except queue.Empty:
                return

    def give(self, who, call, data):
        try:
            self.p.stdin.write(f'S {who} {call} {data}\n')
            self.p.stdin.flush()
        except OSError:
            pass

    def end(self):
        try:
            self.p.stdin.close()
            self.p.wait(5)
        except (OSError, subprocess.TimeoutExpired):
            self.p.kill()


def meet(n, host_kind, guest_kind, lan=None, twice=False):
    """What came of it: ('through', seconds) or ('no way', the guest's text)."""
    host, guest = Pc('host', n, host_kind, lan), Pc('guest', n + 1, guest_kind, lan)
    result, whole, settled, t0 = None, False, False, time.time()
    try:
        while time.time() - t0 < 25 and not (result and (whole or result[0] != 'through')):
            for m in guest.take():
                if m[0] == 'S':
                    for _ in range(2 if twice else 1):               # the lobby may say a thing twice
                        host.give('g1', 0, m[3])
                elif m[0] == 'C':
                    result = ('through', int(m[1]) / 1000)
                elif m[0] in 'EX':
                    result = ('no way', ' '.join(m[1:]))
            for m in host.take():
                if m[0] == 'S':
                    guest.give('-', 0, m[3])
                elif m[0] == 'M':
                    whole = m[1] == '1'
                elif m[0] == 'D':
                    settled = True
            time.sleep(0.005)
        if result and result[0] == 'through' and not (whole and settled):
            return ('broken', f'whole={whole} settled={settled}')
        return result or ('nothing', '')
    finally:
        host.end()
        guest.end()


def main():
    stun = subprocess.Popen([sys.executable, STUN, '--host', '127.0.100.1', '--port', '3478'],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    jobs = [(h, g, None) for h in KINDS for g in KINDS] + [('port', 'port', 90), ('symmetric', 'symmetric', 91)]
    if ONE:
        jobs = [(ONE[0], ONE[1], None)]
    out, lock, bad = {}, threading.Semaphore(6), []

    def one(i, job):
        with lock:
            out[job] = meet(2 + 2 * i, job[0], job[1], job[2], twice=i % 3 == 0)
    try:
        time.sleep(1)
        if stun.poll() is not None:
            sys.exit('the STUN server did not start')
        ts = [threading.Thread(target=one, args=(i, j)) for i, j in enumerate(jobs)]
        [t.start() for t in ts]
        [t.join() for t in ts]
    finally:
        stun.kill()
    for (h, g, lan), r in out.items():
        want = 'no way' if lan is None and g in FREE.get(h, ()) else 'through'
        good = r[0] == want
        bad += [] if good else [(h, g, lan)]
        print(f"{'ok  ' if good else 'FAIL'} host {h:10} guest {g:10} {'same home' if lan else '':10} {r[0]} {r[1]}")
    print(f'{len(out)} pairs, {len(bad)} not as expected')
    sys.exit(1 if bad else 0)


main()
