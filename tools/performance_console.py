import os
import shlex
import sys


class InteractiveConsole:
    def __init__(self):
        self.stdout = None
        self.stderr = None
        self.provenance = None
        self._active = False

    def __enter__(self):
        if self._active:
            raise RuntimeError("interactive console is already active")
        self._active = True
        try:
            if not all(stream is not None and os.isatty(stream.fileno())
                       for stream in (sys.stdout, sys.stderr)):
                raise OSError("stdout and stderr must both be terminal file descriptors")
            self.stdout, self.stderr = sys.stdout, sys.stderr
            self.provenance = {"kind": "posix-terminal", "verified": True}
            return self
        except (OSError, AttributeError, ValueError) as error:
            self.close()
            command = [sys.executable, *sys.argv]
            raise RuntimeError("cannot establish unredirected console output: " + str(error) +
                               "; run this command in an interactive terminal: " + shlex.join(command)) from error
        except BaseException:
            self.close()
            raise

    def __exit__(self, exception_type, exception, traceback):
        self.close()
        return False

    def close(self):
        self._active = False
        self.stdout, self.stderr = None, None
