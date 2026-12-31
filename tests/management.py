"""Run a paginated dictionary query and a stalled client alongside real key events."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import time

cli = sys.argv[1]
profile = Path(os.environ["FINPUT_PROFILE"])
profile.mkdir()
seed = profile / "rime.lua"
seed.write_text(r"""
do
  local db = LevelDb("finput_words")
  assert(db:open())
  for i = 1, 135 do
    assert(db:update("finput_zh/test" .. i, "\t测试自造词" .. i))
  end
end
collectgarbage("collect")
""")
parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
parent.settimeout(3)


def key(letter):
    parent.send(struct.pack("=6I17s17s257s26s3x", 1, 0, 0, ord(letter), 0, 0, b"", b"", b"", b""))
    result = parent.recv(65536)
    assert result and result[0] & 1, result[:32]


def manage(request, success=True):
    result = subprocess.run([cli, "--manage-words", "zh", request],
                            capture_output=True, text=True, timeout=4)
    assert (result.returncode == 0) == success, result
    return result.stdout.splitlines()


with subprocess.Popen([cli, "--worker"], stdin=child) as worker:
    child.close()
    try:
        key("n")
        seed.unlink()
        path, = Path(os.environ["XDG_RUNTIME_DIR"]).glob("finput-manage-*.sock")
        with socket.socket(socket.AF_UNIX) as stalled:
            stalled.connect(str(path))
            stalled.sendall(b"zh\nli")
            time.sleep(.04)
            start = time.monotonic()
            key("i")
            elapsed = time.monotonic() - start
            print(f"key during incomplete request: {elapsed*1000:.1f} ms")
            assert elapsed < .3, elapsed
        expected = {f"test{i}\t测试自造词{i}" for i in range(1, 136)}
        rows = manage("list")
        assert len(rows) == 135 and set(rows) == expected, len(rows)
        manage("invalid", False)
        manage("delete_batch\nbad", False)
        assert manage("delete_batch\n" + "\n".join(rows[:64])) == ["64"]
        assert set(manage("list")) == expected - set(rows[:64])
        key("h")
    finally:
        parent.close()
        worker.wait(timeout=3)
    assert worker.returncode == 0
manage("invalid", False)
assert set(manage("list")) == expected - set(rows[:64])
