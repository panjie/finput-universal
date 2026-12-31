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
    return result.stdout


run('nihao\n1\nshurufa\n:space\n', '1. 你好', 'commit 你好', 'commit 输入法')
run('ni\n:next\n:prev\n:back\n:esc\n', '1. 你\n', '1. 你\n',
    'preedit n cursor 1', 'preedit  cursor 0')
run(':ja\nnihongo\n:space\n:enter\ntoukyou\n:1\n',
    'preedit にほんご', 'commit 日本語', 'commit 東京')
run(':zh\nni\n:en\na\n:zh\nhao\n', 'pass a', '1. 好')

before_commit = run("nihao\n\n:space\n", "1. 你好", "commit 你好").split("commit ")[0]
_, typed, blank = before_commit.split("preedit ")
assert typed == blank, (typed, blank)
run(":en\n你好😀é\n", "pass 你\npass 好\npass 😀\npass é\n")
run(":zh\nnihao界\n:space\n", "pass 界", "1. 你好", "commit 你好")
run(":ja\r\nnihongo\r\n:space\r\n:enter\r\n", "commit 日本語")
run("vv\n:back\n", "preedit · cursor 2", "preedit  cursor 0")

# A truncated sequence must not swallow the next ASCII key.
invalid = subprocess.run([sys.argv[1]], input=b":en\n\xf0x\n",
                         capture_output=True, check=True)
assert "pass �\npass x\n" in invalid.stdout.decode(), invalid
