"""Assemble pinned AMD dependencies outside the Adaptive Ray Tracing checkout."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
from urllib.request import urlopen


ROOT = Path(__file__).resolve().parents[1]
INTEGRATIONS = ROOT / "Integrations"
LOCK = json.loads((INTEGRATIONS / "dependencies.json").read_text(encoding="utf-8"))
CAGE_PATCH = ROOT / "Tools/Experimental/TetrahedralMLAS/playground.patch"


def git(directory, *args, capture=False, check=True):
    argv = ["git", "-C", str(directory), "-c", "core.longpaths=true", "-c",
            "core.autocrlf=false", *args]
    return subprocess.run(argv, capture_output=capture, check=check)


def git_text(directory, *args):
    return git(directory, *args, capture=True).stdout.decode("utf-8").strip()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def overlay_source(path):
    return (ROOT / path).read_bytes().replace(b"\r\n", b"\n")


def inputs(name, playground_base_only):
    patches, overlay = [], []
    if name == "fidelityfx":
        patches.extend([INTEGRATIONS / "fidelityfx-sdk-2.4.0.patch",
                        INTEGRATIONS / "legacy-sssr.patch"])
        # This tree tracks only project-owned additions under these original SDK paths.
        entries = git(ROOT, "ls-files", "-z", "--", "Kits", "Samples", capture=True)
        overlay = [Path(path) for path in entries.stdout.decode().split("\0") if path]
    if name == "playground":
        patches.append(INTEGRATIONS / "playground-base.patch")
        if CAGE_PATCH.is_file() and not playground_base_only:
            patches.append(CAGE_PATCH)
    return patches, overlay


def validate_tree(path, recipe):
    stamp = path / ".git/adaptive-ray-tracing-materialized.json"
    if not stamp.is_file():
        raise ValueError(f"{path} exists without a materialization stamp.")
    saved = json.loads(stamp.read_text(encoding="utf-8"))
    if saved["recipe"] != recipe or git_text(path, "rev-parse", "HEAD") != recipe["commit"]:
        raise ValueError(f"{path} was assembled with a different recipe.")
    if (git_text(path, "write-tree") != saved["tree"] or
            git(path, "diff", "--quiet", "--ignore-submodules=untracked", check=False).returncode):
        raise ValueError(f"{path} contains source changes. Use another output directory.")
    for subpath, pin in recipe.get("submodules", {}).items():
        submodule = path / subpath
        if (git_text(submodule, "rev-parse", "HEAD") != pin or
                git(submodule, "diff", "--quiet", "HEAD", check=False).returncode):
            raise ValueError(f"{submodule} does not match its pinned source.")


def import_sources(source, imports):
    for relative, download in imports.items():
        target = source / relative
        if target.exists():
            raise ValueError(f"Imported file {relative} already exists upstream.")
        with urlopen(download["url"], timeout=30) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != download["sha256"]:
            raise ValueError(f"Imported file {relative} failed the SHA-256 check.")
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        git(source, "add", "--", relative)


def materialize(output, name, playground_base_only):
    dependency = LOCK[name]
    patches, overlay = inputs(name, playground_base_only)
    recipe = {**dependency, "patches": [digest(path) for path in patches],
              "overlay": {path.as_posix(): hashlib.sha256(overlay_source(path)).hexdigest()
                          for path in overlay}}
    target = output / name
    if target.exists():
        validate_tree(target, recipe)
        print(f"Reused {target}", flush=True)
        return

    with tempfile.TemporaryDirectory(prefix=f".{name}-", dir=output) as temp:
        source = Path(temp) / name
        source.mkdir()
        git(source, "init", "--quiet")
        git(source, "config", "core.longpaths", "true")
        git(source, "config", "core.autocrlf", "false")
        git(source, "remote", "add", "origin", dependency["repository"])
        git(source, "fetch", "--quiet", "--depth", "1", "origin", dependency["ref"])
        if git_text(source, "rev-parse", "FETCH_HEAD^{commit}") != dependency["commit"]:
            raise ValueError(f"{name} resolved to a different commit than the lock file.")
        git(source, "checkout", "--quiet", "--detach", dependency["commit"])
        for subpath, pin in dependency.get("submodules", {}).items():
            git(source, "submodule", "update", "--init", "--depth", "1", "--", subpath)
            if git_text(source / subpath, "rev-parse", "HEAD") != pin:
                raise ValueError(f"{subpath} resolved to a different submodule commit.")
        import_sources(source, dependency.get("imports", {}))
        for patch in patches:
            git(source, "apply", "--check", str(patch))
            git(source, "apply", "--index", str(patch))
        for relative in overlay:
            item = source / relative
            if item.exists():
                raise ValueError(f"Overlay file {relative} already exists upstream.")
            item.parent.mkdir(parents=True, exist_ok=True)
            item.write_bytes(overlay_source(relative))
        if overlay:
            git(source, "add", "--", *[path.as_posix() for path in overlay])
        tree = git_text(source, "write-tree")
        stamp = source / ".git/adaptive-ray-tracing-materialized.json"
        stamp.write_text(json.dumps({"recipe": recipe, "tree": tree}, indent=2), encoding="utf-8")
        source.rename(target)
    print(f"Materialized {target}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--component", action="append", choices=LOCK, required=True)
    parser.add_argument("--playground-base-only", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    if output.is_relative_to(ROOT):
        parser.error("--output must be outside this Git checkout.")
    output.mkdir(parents=True, exist_ok=True)
    try:
        for name in dict.fromkeys(args.component):
            materialize(output, name, args.playground_base_only)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
