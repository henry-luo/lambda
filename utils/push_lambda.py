#!/usr/bin/env python3
"""Commit and publish initialized repositories from the leaves upward."""

import os
from pathlib import Path
import subprocess
import sys


def git(repo, *args, check=True):
    return subprocess.run(
        ["git", "-C", str(repo), *args], text=True, stdout=subprocess.PIPE,
        check=check,
    ).stdout.strip()


def collect(repo):
    if git(repo, "rev-parse", "--show-toplevel") != str(repo):
        raise ValueError(f"submodule is not initialized: {repo}")
    if git(repo, "ls-files", "-u"):
        raise ValueError(f"resolve conflicts first: {repo}")
    children = []
    # Gitlinks, not directory traversal, determine which repositories belong here.
    entries = git(repo, "ls-files", "--stage", "-z").split("\0")
    for entry in entries:
        if entry and entry.startswith("160000 "):
            children.append(collect(repo / entry.split("\t", 1)[1]))
    return (repo, children)


def is_ancestor(repo, older, newer):
    result = subprocess.run(["git", "-C", str(repo), "merge-base", "--is-ancestor",
                             older, newer])
    if result.returncode not in (0, 1):
        raise ValueError(f"could not compare commits in {repo}")
    return result.returncode == 0


def detached_target(repo):
    # Several local branches at the detached commit's base can share an upstream.
    local_refs = git(repo, "for-each-ref", "--format=%(refname) %(objectname)",
                     "refs/heads/").splitlines()
    configured = set()
    for line in local_refs:
        ref, commit = line.split()
        branch = ref.removeprefix("refs/heads/")
        remote = git(repo, "config", "--get", f"branch.{branch}.remote", check=False)
        merge = git(repo, "config", "--get", f"branch.{branch}.merge", check=False)
        if (remote == "origin" and merge.startswith("refs/heads/")
                and is_ancestor(repo, commit, "HEAD")
                and git(repo, "rev-parse", "--verify", "--quiet",
                        "refs/remotes/origin/" + merge.removeprefix("refs/heads/"),
                        check=False)):
            configured.add(merge)
    if len(configured) == 1:
        return next(iter(configured))
    if len(configured) > 1:
        raise ValueError(f"cannot select a unique configured origin branch for detached checkout: {repo}")

    # Otherwise use only a unique nearest ancestor; a default branch can be unrelated.
    refs = git(repo, "for-each-ref", "--format=%(refname) %(objectname) %(symref)",
               "refs/remotes/origin/").splitlines()
    candidates = []
    for line in refs:
        parts = line.split()
        if len(parts) != 2 or not is_ancestor(repo, parts[1], "HEAD"):
            continue
        candidates.append((parts[0], parts[1]))
    nearest = [(ref, commit) for ref, commit in candidates if not any(
        commit != other and is_ancestor(repo, commit, other)
        for _, other in candidates)]
    if len(nearest) != 1:
        raise ValueError(f"cannot select a unique origin branch for detached checkout: {repo}; switch to a branch")
    return "refs/heads/" + nearest[0][0].removeprefix("refs/remotes/origin/")


def commit_changes(repo, message):
    merge = git(repo, "rev-parse", "--git-path", "MERGE_HEAD")
    merge_path = Path(merge) if os.path.isabs(merge) else repo / merge
    dirty = git(repo, "status", "--porcelain", "--untracked-files=normal",
                "--ignore-submodules=none")
    # Avoid locking an unchanged repository's index; this also preserves empty merge commits.
    if not dirty and not merge_path.exists():
        return False
    git(repo, "add", "-A")
    staged = subprocess.run(["git", "-C", str(repo), "diff", "--cached", "--quiet"]).returncode
    if staged not in (0, 1):
        raise ValueError(f"could not inspect staged changes: {repo}")
    if staged or merge_path.exists():
        git(repo, "commit", "-m", message)
        return True
    return False


def pull_target(repo):
    branch = git(repo, "symbolic-ref", "--quiet", "--short", "HEAD", check=False)
    if not branch:
        published = git(repo, "branch", "-r", "--contains", "HEAD", "--list", "origin/*")
        dirty = bool(git(repo, "status", "--porcelain", "--untracked-files=normal",
                         "--ignore-submodules=none"))
        if not dirty and published:
            return None
        target = detached_target(repo)
        remote_branch = target.removeprefix("refs/heads/")
        return "origin", f"refs/remotes/origin/{remote_branch}"

    remote = git(repo, "config", "--get", f"branch.{branch}.remote", check=False)
    target = git(repo, "config", "--get", f"branch.{branch}.merge", check=False)
    if not remote or remote == "." or not target.startswith("refs/heads/"):
        raise ValueError(f"configure a remote upstream for {repo} branch {branch}")
    return remote, "@{upstream}"


def gitlink_revision(repo, ref, child_repo):
    path = child_repo.relative_to(repo).as_posix()
    entry = git(repo, "ls-tree", ref, "--", f":(literal){path}")
    if entry.startswith("160000 "):
        return entry.split("\t", 1)[0].split()[2]
    return None


def missing_gitlinks(node, ref):
    repo, children = node
    missing = []
    for child in children:
        child_repo, _ = child
        revision = gitlink_revision(repo, ref, child_repo)
        if revision is None:
            continue
        if git(child_repo, "rev-parse", "--verify", "--quiet", f"{revision}^{{commit}}", check=False):
            missing.extend(missing_gitlinks(child, revision))
        else:
            missing.append(f"{child_repo} at {revision}")
    return missing


def integrate(node, message):
    repo, children = node
    for child in children:
        integrate(child, message)

    # Record child merges in the parent before merging its own upstream.
    commit_changes(repo, message)
    git(repo, "fetch", "origin", "--prune")
    target = pull_target(repo)
    if target is None:
        print(f"Already published (detached): {repo}", flush=True)
        return

    remote, upstream = target
    if remote != "origin":
        git(repo, "fetch", remote, "--prune")
    # Fetch can advance a remote-tracking ref before its submodule fetch fails.
    # A later fetch may succeed without retrying those same gitlinks.
    if children and not is_ancestor(repo, upstream, "HEAD"):
        missing = missing_gitlinks(node, upstream)
        if missing:
            raise ValueError(f"cannot merge {upstream} into {repo}; missing submodule commits: "
                             f"{', '.join(missing)}; publish the commits and rerun")
    merge = subprocess.run(["git", "-C", str(repo), "merge", "--no-edit", upstream],
                           text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if merge.returncode:
        conflicts = git(repo, "ls-files", "-u")
        if conflicts:
            paths = sorted({line.split("\t", 1)[-1] for line in conflicts.splitlines()})
            raise ValueError(f"merge conflicts in {repo}: {', '.join(paths)}; resolve, commit, then rerun")
        details = merge.stdout.strip()
        raise ValueError(f"could not merge {upstream} into {repo}: {details}")
    print(f"Integrated {upstream} into {repo}", flush=True)


def sync_gitlinks(node):
    repo, children = node
    for child in children:
        child_repo, _ = child
        revision = gitlink_revision(repo, "HEAD", child_repo)
        if revision is None:
            continue
        # A parent merge can advance a pin after the child has been integrated.
        # Fast-forward the checkout so a retry cannot stage the previous pin.
        if revision != git(child_repo, "rev-parse", "HEAD"):
            if not is_ancestor(child_repo, "HEAD", revision):
                raise ValueError(f"cannot fast-forward {child_repo} to {revision}; reconcile the checkout before retrying")
            git(child_repo, "merge", "--ff-only", revision)
        sync_gitlinks(child)


def publish(node):
    repo, children = node
    for child in children:
        publish(child)
    branch = git(repo, "symbolic-ref", "--quiet", "--short", "HEAD", check=False)
    dirty = bool(git(repo, "status", "--porcelain", "--untracked-files=normal",
                     "--ignore-submodules=none"))
    if not branch and not dirty and git(repo, "branch", "-r", "--contains", "HEAD", "--list", "origin/*"):
        print(f"Already published (detached): {repo}", flush=True)
        return
    remote = git(repo, "config", "--get", f"branch.{branch}.remote") if branch else "origin"
    target = git(repo, "config", "--get", f"branch.{branch}.merge") if branch else detached_target(repo)
    print(f"Publishing {repo} ({branch or 'detached'} -> {remote}/{target})", flush=True)
    git(repo, "push", remote, f"HEAD:{target}")


def main():
    message = (os.environ.get("message") or os.environ.get("MESSAGE", "")).strip()
    if not message:
        raise ValueError("provide a commit message: make push-lambda message='...'")
    root = Path(git(Path.cwd(), "rev-parse", "--show-toplevel")).resolve()
    tree = collect(root)
    integrate(tree, message)
    sync_gitlinks(tree)
    publish(tree)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, subprocess.CalledProcessError) as exc:
        print(f"push-lambda: {exc}", file=sys.stderr)
        sys.exit(1)
