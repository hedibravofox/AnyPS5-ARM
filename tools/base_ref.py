import re
import subprocess

PROJECT = "hedibravofox/AnyPS5-ARM-native"
FALLBACKS = ("refs/remotes/origin/main", "refs/heads/main")
PROJECT_URL = re.compile(rf"(?:^|[/@])github\.com[:/]{re.escape(PROJECT)}(?:\.git)?/?$", re.IGNORECASE)


def git(repo, *arguments):
    return subprocess.run(["git", "-C", str(repo), *arguments], capture_output=True, text=True, encoding="utf-8", errors="replace")


def project_remotes(repo):
    remotes = []
    for line in git(repo, "config", "--get-regexp", r"^remote\..*\.url$").stdout.splitlines():
        key, _, url = line.partition(" ")
        name = key.removeprefix("remote.").removesuffix(".url")
        if PROJECT_URL.search(url.strip()) and name not in remotes:
            remotes.append(name)
    return remotes


def candidates(repo):
    refs = [f"refs/remotes/{name}/main" for name in project_remotes(repo)]
    return tuple(dict.fromkeys([*refs, *FALLBACKS]))


def resolve(repo, name=None):
    if name:
        return name
    names = candidates(repo)
    for candidate in names:
        found = git(repo, "rev-parse", "--verify", "--quiet", f"{candidate}^0")
        if found.returncode == 0:
            return candidate
        if found.returncode != 1:
            detail = found.stderr.strip() or f"exit status {found.returncode}"
            raise ValueError(f"{repo}: Git could not resolve the base branch: {detail}")
    raise ValueError(f"no base branch found ({', '.join(names)}); fetch {PROJECT} or pass --base")
