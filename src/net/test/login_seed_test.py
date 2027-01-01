"""Two fresh clients must not draw the same cipher seed (login_seed_test.c).

    python3 net/test/login_seed_test.py [runner] <login_seed_test>
"""

import subprocess
import sys


def one_client():
    run = subprocess.run(sys.argv[1:], capture_output=True, text=True, timeout=60)
    lines = {}
    for line in run.stdout.splitlines():
        words = line.split()
        if len(words) == 6:
            lines[words[0], words[1]] = words[2:]
        else:
            print("login-seed:", line)
    if run.returncode or len(lines) != 5:
        sys.exit("login-seed: FAIL: the client ended with %d and %d logins\n%s"
                 % (run.returncode, len(lines), run.stderr))
    return lines


first, second = one_client(), one_client()
failures = 0
for key, stream in first.items():
    same = stream == second[key]
    if same != (key[1] == "stated"):
        print("login-seed: FAIL: %s, seed %s: two clients draw %s"
              % (key[0], key[1], "the same" if same else "different ones"))
        failures += 1
if failures:
    sys.exit(1)
print("login-seed: two clients share no seed on %s; a stated one is the same"
      % ", ".join(key[0] for key in first if key[1] == "system"))
