"""On a cloud machine: runs the tests given on stdin as JSON ([{name, args, env, timeout}]: Python tests of ctest, paths
relative to the checkout), four at once, longest first. A line of JSON each as it ends: {name, code, seconds, looked, out}."""
import concurrent.futures
import json
import os
import subprocess
import sys
import tempfile
import time

ROOT = os.getcwd()
HERE = os.path.dirname(os.path.abspath(__file__))


def one(test: dict) -> dict:
    with tempfile.TemporaryDirectory(prefix='cloud-test-') as tmp:
        looked = os.path.join(tmp, 'looked')
        env = {**os.environ, **test['env'], 'PYTHONPATH': HERE + ':' + os.environ['PYTHONPATH'], 'TMPDIR': tmp,
               'EDF6_CLOUD_LOOKED': looked, 'EDF6_DERIVED_CACHE': os.path.expanduser('~/edf6-derived'),
               'EDF6_INSTALL_CACHE': os.path.expanduser('~/edf6-install')}
        started = time.time()
        try:
            r = subprocess.run([sys.executable, *test['args']], cwd=ROOT, env=env, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=test['timeout'])
            code, out = r.returncode, r.stdout
        except subprocess.TimeoutExpired as e:
            code, out = -1, (e.stdout or b'') + b'\ntimed out'
        try:
            with open(looked, encoding='utf-8') as f:
                seen = sorted(set(f.read().split('\n')) - {''})
        except FileNotFoundError:
            seen = []
        return {'name': test['name'], 'code': code, 'seconds': round(time.time() - started, 1), 'looked': seen[:5],
                'out': out.decode('utf-8', 'replace')[-6000:]}


def main() -> int:
    tests = json.load(sys.stdin)
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as pool:
        for done in concurrent.futures.as_completed([pool.submit(one, t) for t in tests]):
            print(json.dumps(done.result()), flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
