"""Differential MARS regressions. All generated files stay in build/regression.
Usage: python tests/run_codegen.py --mars D:/Download/mars-2026-BUAA.jar
An optional --baseline build/CompilerBaseline.exe compares the previous backend.
"""
import argparse
import re
import subprocess
import json
import random
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

def run(args, cwd, data=''):
    p = subprocess.run([str(a) for a in args], cwd=cwd, input=data,
                       text=True, encoding='utf-8', errors='replace',
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=120)
    if p.returncode or 'Error' in p.stdout or 'Exception' in p.stderr:
        raise RuntimeError(f'{args}\n{p.stdout}\n{p.stderr}')
    return p.stdout

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--mars', required=True)
    ap.add_argument('--baseline')
    ap.add_argument('--case', action='append', help='Only run selected case names')
    args = ap.parse_args()
    compiler = ROOT / 'build/Compiler.exe'
    cases = [(p.stem, p.read_text(encoding='utf-8-sig'), '', None)
             for p in (ROOT/'tests/cases').glob('*.sy')]
    cases = [(n, s, '3\n1\n2\n3\n2\n4\n5\n' if n=='fft' else d,
              '4: 4 13 22 15' if n=='fft' else e) for n,s,d,e in cases]
    rng = random.Random(19)
    values = [-2147483648,-2147483647,-998244354,-998244353,-1,0,1,
              998244352,998244353,2147483647]
    values += [rng.randint(-2147483648,2147483647) for _ in range(80)]
    fft = (ROOT/'tests/cases/fft.sy').read_text(encoding='utf-8')
    for name, a, b in [('fft_single', [9], [7]), ('fft_eight', [1,0,3,5,2], [4,1,6]),
                       ('fft_sixteen', [3,1,0,5,4,7,2,9,1], [0,2,3,1])]:
        convolution = [0] * (len(a) + len(b) - 1)
        for i, x in enumerate(a):
            for j, y in enumerate(b):
                convolution[i+j] += x*y
        data = ''.join(f'{x}\n' for x in [len(a), *a, len(b), *b])
        cases.append((name, fft, data, f'{len(convolution)}: ' + ' '.join(map(str, convolution))))
    divisors = [2,3,5,7,8,13,31,127,1024,65537,998244353,2147483647]
    source = 'int main(){int i=0; int x; while(i<90){x=get_int();'
    source += ''.join(f'printf("%d %d\\n", x/{d}, x%{d});' for d in divisors)
    source += 'i=i+1;}return 0;}'
    expected = []
    for v in values:
        for d in divisors:
            q = abs(v)//d * (-1 if v<0 else 1)
            expected.extend([str(q), str(v-q*d)])
    cases.append(('division', source, ''.join(f'{v}\n' for v in values), ' '.join(expected)))
    for p in (ROOT.parent/'grammar').glob('testfile*.txt'):
        inp = p.with_name(p.name.replace('testfile', 'input'))
        expected = p.with_name(p.name.replace('testfile', 'output'))
        cases.append(('grammar_'+p.stem, p.read_text(encoding='utf-8-sig'),
                      inp.read_text(encoding='utf-8-sig') if inp.exists() else '',
                      expected.read_text(encoding='utf-8-sig') if expected.exists() else None))
    for p in (ROOT.parent/'ast_demo').glob('demo*.sy'):
        if p.stem == 'demo4': continue  # intentionally invalid semantic example
        cases.append((p.stem, p.read_text(encoding='utf-8-sig'), '', None))
    passed = 0
    for name, source, data, expected in cases:
        if args.case and name not in args.case: continue
        outputs = []
        modes = [('O0', compiler, '-O0'), ('O2', compiler, '-O2')]
        if args.baseline: modes.insert(0, ('baseline', Path(args.baseline).resolve(), '-q'))
        for mode, exe, opt in modes:
            work = ROOT/'build/regression'/name/mode
            work.mkdir(parents=True, exist_ok=True)
            (work/'testfile.txt').write_text(source, encoding='utf-8')
            error = work/'error.txt'
            if error.exists(): error.unlink()
            run([exe, opt, '--dump-ir', 'test'], work)
            if error.exists() and error.read_text():
                raise RuntimeError(f'{name}: semantic errors: {error.read_text()}')
            flags = (['--no-copyright', '--instruction-count', '--max-steps=10000000',
                      '--assemble-error-exit-code=2', '--simulate-error-exit-code=3',
                      '--instruction-statistics=stats.json'] if '2026' in args.mars
                     else ['nc', 'ic', 'ae2', 'se3', '10000000'])
            out = run(['java', '-jar', args.mars, *flags, 'mips.txt'], work, data)
            outputs.append(out)
        # MARS appends its dynamic instruction count. Compare program output only.
        programs = [re.sub(r'\n\d+\s*$', '', o) for o in outputs]
        if len(set(programs)) != 1:
            raise AssertionError(f'{name}: output mismatch\n{outputs}')
        if expected is not None and programs[-1].split() != expected.split():
            raise AssertionError(f'{name}: expected {expected!r}, got {programs[-1]!r}')
        metrics = []
        for m, o in zip(modes, outputs):
            stats = ROOT/'build/regression'/name/m[0]/'stats.json'
            if stats.exists():
                stat = json.loads(stats.read_text())
                metrics.append((m[0], stat['totalInstructionCount'], stat['finalCycles']))
            else: metrics.append((m[0], re.findall(r'\d+\s*$', o)[-1].strip()))
        print(name, metrics, flush=True)
        passed += 1
    print(f'PASS: {passed} cases')
    # Preserve the driver's default filesystem contract and diagnostics.
    for option in ('default', 'quiet', 'error'):
        work = ROOT/'build/regression/io'/option
        work.mkdir(parents=True, exist_ok=True)
        for artifact in ('error.txt', 'symbol.txt', 'mips.txt'):
            path = work/artifact
            if path.exists(): path.unlink()
        source = ('int main(){return 0;}' if option!='error' else
                  (ROOT.parent/'ast_demo/demo4.sy').read_text(encoding='utf-8-sig'))
        (work/'testfile.txt').write_text(source, encoding='utf-8')
        run([compiler, *(['-q'] if option=='quiet' else [])], work)
        if option=='error':
            assert (work/'error.txt').read_text() == '4 e\n5 c\n'
            assert not (work/'symbol.txt').exists() and not (work/'mips.txt').exists()
        else:
            assert (work/'mips.txt').exists()
            assert (work/'symbol.txt').exists() == (option=='default')
            assert not (work/'error.txt').exists()
        assert not list(work.glob('*.ir.txt'))
    print('PASS: default/quiet/error file outputs')

if __name__ == '__main__': main()
