"""Exercise actual Lua components and Rime commits, including raw key handling."""
import subprocess
import sys


def run(keys, *expected):
    result = subprocess.run([sys.argv[1]], input=keys, text=True,
                            capture_output=True, check=True)
    if result.stderr:
        raise RuntimeError(result.stderr)
    output = result.stdout
    for value in expected:
        if value not in output:
            raise AssertionError(f'{value!r} missing from {output!r}')
        output = output.split(value, 1)[1]


run('nihao\n1\nshurufa\n:space\n', '1. 你好', 'commit 你好', 'commit 输入法')
run('ni\n:next\n:prev\n:back\n:esc\n', '1. 你\n', '1. 你\n',
    'preedit n cursor 1', 'preedit  cursor 0')
run(':ja\nnihongo\n:space\n:enter\ntoukyou\n:1\n',
    'preedit にほんご', 'commit 日本語', 'commit 東京')
run(':zh\nni\n:en\na\n:zh\nhao\n', 'pass a', '1. 好')
