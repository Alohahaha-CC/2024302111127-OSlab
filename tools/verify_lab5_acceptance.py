"""在 WSL 中运行现有验收程序，保留串口日志；不修改内核或课程测试。"""
import argparse
import importlib.util
import pathlib
import re
import selectors
import subprocess
import sys
import tempfile
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--tree', default='os-kernel')
    parser.add_argument('--out', default='docs/lab5验收日志')
    args = parser.parse_args()
    tree = pathlib.Path(args.tree).resolve()
    out = pathlib.Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    subprocess.run(['make'], cwd=tree, check=True)
    proc = subprocess.Popen(
        ['qemu-system-riscv64', '-machine', 'virt', '-bios', 'none',
         '-kernel', 'kernel/kernel', '-smp', '1', '-nographic'],
        cwd=tree, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT, bufsize=0)
    sel = selectors.DefaultSelector()
    sel.register(proc.stdout, selectors.EVENT_READ)
    buf = ''
    cases = [('hi', r'user program running', 20),
             ('echo hi', r'T5-3 PASS', 20),
             ('zerocopy', r'T5-1 PASS', 30),
             ('cowpair', r'T5-2 PASS', 30),
             ('cowtest', r'cowtest PASS: all checks', 90),
             ('bench', r'PASS: bench', 180),
             ('badaccess', r'TEST-3a PASS[\s\S]*TEST-3b PASS', 30),
             ('selftest3', r'SELFTEST-3a PASS[\s\S]*SELFTEST-3b PASS', 30),
             ('memcap', r'TEST-4 PASS', 90),
             ('memcap', r'TEST-4 PASS', 90),
             ('alt', r'alt done', 180),
             ('stride_test', r'PASS: stride', 240)]
    with (out / 'single-core.log').open('w', encoding='utf-8') as log:
        def wait_for(pattern, timeout, start=0):
            nonlocal buf
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                if re.search(pattern, buf[start:]):
                    return
                for key, _ in sel.select(0.2):
                    chunk = key.fileobj.read(4096)
                    if not chunk:
                        raise RuntimeError('QEMU 提前退出')
                    text = chunk.decode('utf-8', errors='replace')
                    buf += text
                    log.write(text)
                    log.flush()
            raise RuntimeError('等待输出超时: ' + pattern)

        try:
            wait_for(r'sh> ', 30)
            if 'L2' not in buf:
                raise RuntimeError('未找到启动页表 dump')
            for name, pattern, timeout in cases:
                start = len(buf)
                proc.stdin.write((name + '\n').encode())
                proc.stdin.flush()
                wait_for(pattern + r'[\s\S]*sh> ', timeout, start)
                output = buf[start:]
                if 'FAIL' in output or 'panic' in output:
                    raise RuntimeError(name + ' 输出失败信息')
                if name == 'alt':
                    letters = ''.join(re.findall('[AB]', output.split('alt done')[0]))
                    switches = sum(a != b for a, b in zip(letters, letters[1:]))
                    if letters.count('A') != 40 or letters.count('B') != 40 or switches < 2:
                        raise RuntimeError('alt 未输出各 40 个交错的 A/B')
                print(name + ': PASS', flush=True)
                for line in output.splitlines():
                    if line.startswith('RESULT'):
                        print(line, flush=True)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
            sel.close()

    # 课程驱动固定挂载 fs.img；临时目录提供占位镜像，不改动驱动参数。
    spec = importlib.util.spec_from_file_location('inject_uart', tree / 'support/inject_uart.py')
    driver = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(driver)
    with tempfile.TemporaryDirectory(prefix='lab4-uart-') as tmp:
        root = pathlib.Path(tmp)
        (root / 'kernel').mkdir()
        (root / 'kernel/kernel').symlink_to(tree / 'kernel/kernel')
        with (root / 'fs.img').open('wb') as disk:
            disk.truncate(1024 * 1024)
        sys.argv = ['inject_uart.py', '--tree', tmp, '--script', str(tree / 'storm.txt'),
                    '--log', str(out / 'uart.log')]
        try:
            driver.main()
        except SystemExit as result:
            if result.code:
                raise
    print('UART regression: PASS', flush=True)


if __name__ == '__main__':
    main()
