"""Package the current source tree and verified Lab5 logs without changing Git history."""
from pathlib import Path
import zipfile

root = Path(__file__).resolve().parent.parent
target = root / '提交-lab5-2024302111127.zip'
files = []
for p in (root / 'os-kernel').rglob('*'):
    rel = p.relative_to(root / 'os-kernel')
    if not p.is_file() or any(x in {'user-flat', 'image', '__pycache__'} for x in rel.parts):
        continue
    if p.suffix in {'.o', '.img', '.log'} or rel.as_posix() in {'kernel/kernel', 'kernel/userimg.S', 'user/usys.S'}:
        continue
    files.append(p)
files.extend(p for p in (root / 'docs/lab5验收日志').rglob('*') if p.is_file())
files.extend(root / 'tools' / n for n in ['verify_lab5_acceptance.py', 'package_lab5.py'])
for folder in ['lab5-v2-20261109']:
    files.extend(p for p in (root / folder).rglob('*') if p.is_file())
files.append(root / 'lab5-实验说明书-学生版-V3.docx')
with zipfile.ZipFile(target, 'w', zipfile.ZIP_DEFLATED) as z:
    for p in sorted(set(files)):
        z.write(p, p.relative_to(root).as_posix())
with zipfile.ZipFile(target) as z:
    assert z.testzip() is None
    for name in ['os-kernel/kernel/kalloc.c', 'os-kernel/user/cowtest.c',
                 'docs/lab5验收日志/single-core.log']:
        assert name in z.namelist()
print(f'{target.name}: {len(files)} files, {target.stat().st_size} bytes, integrity PASS')
