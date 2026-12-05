"""Package before/after compiler outputs with the course filename prefix."""
import argparse
from pathlib import Path
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('prefix', help='testfile number followed by student ID and name')
    parser.add_argument('--compiler', type=Path, default=ROOT / 'build/Compiler.exe')
    parser.add_argument('--output', type=Path, default=ROOT / 'build')
    args = parser.parse_args()
    if not args.prefix or Path(args.prefix).name != args.prefix or args.prefix in ('.', '..'):
        parser.error('prefix must be a filename')
    compiler = args.compiler.resolve()
    source = args.source.read_bytes()
    args.output.mkdir(parents=True, exist_ok=True)
    archive = args.output / (args.prefix + '.zip')
    with tempfile.TemporaryDirectory(dir=args.output) as tmp:
        work = Path(tmp)
        (work / 'testfile.txt').write_bytes(source)
        with ZipFile(work / 'outputs.zip', 'w', ZIP_DEFLATED) as bundle:
            for opt, stage, dump in [('-O0', '优化前', 'before'), ('-O2', '优化后', 'after')]:
                subprocess.run([compiler, opt, '-q', '--dump-ir', 'ir'], cwd=work, check=True)
                if (work / 'error.txt').exists():
                    raise ValueError((work / 'error.txt').read_text())
                for path, kind in [(work / f'ir.{dump}.ir.txt', '中间'), (work / 'mips.txt', '目标')]:
                    bundle.write(path, f'{args.prefix}_{stage}{kind}代码.txt')
        (work / 'outputs.zip').replace(archive)
    print(archive.resolve())


if __name__ == '__main__':
    main()
