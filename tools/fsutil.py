"""[UIT 0496] One way to swap a finished file into place on Windows.

os.replace(part, final) fails with "[WinError 5] Access is denied" (or 32, a sharing violation) when something has the
destination or the new file open for a moment: Windows Defender scanning a file that was just written, the search
indexer, a backup tool, or one of our own readers (Python opens files without share-delete). It is almost always over
within a second, so replace_retry() tries again with a growing pause for about ten seconds; if the replace still
cannot be done it copies the new file over the old one and removes it, and only then gives up (raises the last error).

  replace_retry(src, dst, timeout=10.0)   the same as os.replace(src, dst), robust
  write_text_atomic(path, text)           a unique part file, flushed, then replace_retry
"""
import os
import shutil
import time

BUSY = (5, 32, 33)   # access denied, sharing violation, lock violation (Windows error numbers)


def _busy(e):
    return isinstance(e, PermissionError) or getattr(e, 'winerror', None) in BUSY


def replace_retry(src, dst, timeout=10.0, sleep=time.sleep, clock=time.monotonic):
    src, dst = os.fspath(src), os.fspath(dst)
    t0, pause, last = clock(), 0.02, None
    while True:
        try:
            os.replace(src, dst)
            return
        except OSError as e:
            if not _busy(e):
                raise
            last = e
        if clock() - t0 >= timeout:
            break
        sleep(pause)
        pause = min(pause * 2, 1.0)
    try:   # still held: the content goes over the old file, then the part file goes
        shutil.copyfile(src, dst)
    except OSError:
        raise last
    try:
        os.remove(src)
    except OSError:
        pass


def write_text_atomic(path, text, encoding='utf-8', timeout=10.0):
    path = os.fspath(path)
    tmp = f'{path}.{os.getpid()}.part'
    try:
        with open(tmp, 'w', encoding=encoding) as f:
            f.write(text)
            f.flush()
            os.fsync(f.fileno())
        replace_retry(tmp, path, timeout)
    finally:
        try:
            os.remove(tmp)
        except OSError:
            pass
