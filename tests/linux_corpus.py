"""Test that the Linux library still makes the original engine's samples.

    python3 tests/linux_corpus.py build/linux [--all] [--jobs N]

Runs cases of the reference corpus (tests/README.md) through libopenorpheus.so
with the original's synthesis (ExactSynthesis) and compares them with the hashes
of the original's output, tests/reference.tsv: a case is its samples and its
index marks. OpenOrpheus's own voices and language data make other sound in most
of the 320 cases (docs/languages.md); the 88 that do not depend on them are in SAME
below, and must be the original's exactly. A quarter of them is run, in some
seconds, or with --all every one, which takes minutes.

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

SAME = '''
    anomalies.currency.off.us-dave anomalies.numbers.off.us-dave en-gb.dates.gb-dave en-gb.greeting.gb-dave
    en-gb.numbers.gb-dave en-gb.pangram.gb-dave en-gb.question.gb-dave en-us.breaks.us-dave en-us.caps.us-dave
    en-us.digits.us-dave en-us.dots.us-brad en-us.dots.us-dave en-us.dots.us-lucy en-us.exclaim.us-dave
    en-us.homographs.us-dave en-us.letter.us-dave en-us.numbers.us-dave en-us.pangram.us-dave en-us.phrases.us-dave
    en-us.quotes.us-dave en-us.times.us-dave en-us.word.us-dave en-us.years.us-dave inline.marks.us-dave
    inline.pause.us-dave inline.pitch.us-dave inline.speed.us-dave inline.spelling.us-dave inline.tone.us-dave
    inline.volume.us-dave inline.wordpause.us-dave lang.greeting.cy lang.greeting.hu lang.greeting.lt
    lang.greeting.ms lang.greeting.ro lang.numbers.cy lang.numbers.lt lang.numbers.ms lang.numbers.ro
    param-extreme.hi.speed-10.us-dave param-extreme.hi.speed-1000.us-dave param.s.balance-l100.us-dave
    param.s.balance-r100.us-dave param.s.bass-m100.us-dave param.s.bass-m50.us-dave param.s.bass-p100.us-dave
    param.s.bass-p50.us-dave param.s.exceptions-0.us-dave param.s.phrasepause-0.us-dave
    param.s.phrasepause-1000.us-dave param.s.phrasepause-2000.us-dave param.s.pitch-150.us-dave
    param.s.pitch-250.us-dave param.s.pitch-500.us-dave param.s.pitch-63.us-dave param.s.pitch-64.us-dave
    param.s.pitch-75.us-dave param.s.prosody-0.us-dave param.s.prosody-100.us-dave param.s.prosody-25.us-dave
    param.s.prosody-75.us-dave param.s.speed-1000.us-dave param.s.speed-150.us-dave param.s.speed-200.us-dave
    param.s.speed-300.us-dave param.s.speed-50.us-dave param.s.speed-500.us-dave param.s.tone-mix.us-dave
    param.s.treble-m100.us-dave param.s.treble-p100.us-dave param.s.volume-0.us-brad param.s.volume-0.us-dave
    param.s.volume-1.us-dave param.s.volume-25.us-dave param.s.volume-50.us-dave param.s.volume-75.us-dave
    param.s.volume-99.us-dave param.s.wordpause-1000.us-dave param.s.wordpause-200.us-dave pts.fox.us-dave
    pts.inline.us-dave pts.marks.us-dave pts.numbers.us-dave pts.params.us-dave pts.question.gb-dave
    spelling.s.spell-1.us-dave spelling.s.spell-31.us-dave
'''.split()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('build')
    ap.add_argument('--all', action='store_true')
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    args = ap.parse_args()
    build = os.path.abspath(args.build)
    cases = SAME if args.all else SAME[::4]
    only = [x for c in cases for x in ('--only', c)]
    with tempfile.TemporaryDirectory() as out:
        r = subprocess.run([sys.executable, '-B', os.path.join(ROOT, 'tools', 'corpus.py'), 'run',
                            '--harness', os.path.join(build, 'orpheus_harness'),
                            '--dll', os.path.join(build, 'libopenorpheus.so'), '--out', out,
                            '--reg', 'ExactSynthesis=1', '--jobs', str(args.jobs)] + only)
        if r.returncode:
            return 1
        ours = corpus.load_manifest(out)
    original = corpus.load_manifest(os.path.join(ROOT, 'tests', 'reference.tsv'))
    other = [c for c in cases if c not in ours or
             any(ours[c][k] != original[c][k] for k in ('status', 'pcm_sha256', 'marks_sha256'))]
    for c in other:
        print(f"FAIL  {c} is not the original's")
    print(f'{len(cases) - len(other)} of {len(cases)} cases are the same as the original')
    return 1 if other else 0


if __name__ == '__main__':
    sys.exit(main())
