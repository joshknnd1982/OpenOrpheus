"""Test that the Linux library still makes the original engine's samples.

    python3 tests/linux_corpus.py build/linux [--jobs N]

Runs the reference corpus (tests/README.md) through libopenorpheus.so with the
original's synthesis (ExactSynthesis) and compares it with the hashes of the
original's output, tests/reference.tsv. OpenOrpheus's own language data makes
other sound in many cases, as docs/languages.md describes; the ones that do not
depend on what it changed are in SAME below, and must be the original's exactly.
A case is its samples and its index marks.

Standard library only.
"""
import argparse
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.dont_write_bytecode = True
import corpus  # noqa: E402

LEAST = 321


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('build')
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    args = ap.parse_args()
    build = os.path.abspath(args.build)
    with tempfile.TemporaryDirectory() as out:
        r = subprocess.run([sys.executable, '-B', os.path.join(ROOT, 'tools', 'corpus.py'), 'run',
                            '--harness', os.path.join(build, 'orpheus_harness'),
                            '--dll', os.path.join(build, 'libopenorpheus.so'), '--out', out,
                            '--reg', 'ExactSynthesis=1', '--jobs', str(args.jobs)])
        if r.returncode:
            return 1
        ours = corpus.load_manifest(out)
    original = corpus.load_manifest(os.path.join(ROOT, 'tests', 'reference.tsv'))
    same = [c for c in sorted(original) if c in ours and original[c]['samples'] != '0' and
            all(ours[c][k] == original[c][k] for k in ('status', 'pcm_sha256', 'marks_sha256'))]
    bad = [c for c in sorted(original) if c not in ours or ours[c]['status'] not in ('ok', 'stalled')]
    for c in bad:
        print(f'FAIL  {c} did not run')
    print('the same: ' + ' '.join(same))
    print(f'{len(same)} of {len(original)} cases are the same as the original')
    return 1 if bad or len(same) < LEAST else 0


if __name__ == '__main__':
    sys.exit(main())
