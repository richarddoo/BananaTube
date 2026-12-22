#!/usr/bin/env python3
"""Apply a verified BananaTube update staged by the in-app updater.

Invoked by launch.sh (from a copy in /tmp) with:
    apply-update.py <app-dir> <update-dir> <state-dir>

The staged zip is checked against pending.sha256, inspected for safe entries and
expected layout, extracted beside the app folder, then swapped in atomically
(the old folder is the rollback on rename failure). Finally the new launch.sh
is executed so the updated app starts immediately. On any failure the current
installation is left untouched and launch.sh starts it instead.
"""
import hashlib
import os
import shutil
import sys
import time
import zipfile

MAX_TOTAL_BYTES = 256 * 1024 * 1024
MAX_ENTRIES = 1000


def log(state_dir, msg):
    line = "%s %s\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), msg)
    try:
        with open(os.path.join(state_dir, "update.log"), "a", encoding="utf-8") as f:
            f.write(line)
    except Exception:
        pass
    try:
        sys.stderr.write("apply-update: " + msg + "\n")
    except Exception:
        pass


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            b = f.read(1 << 20)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def safe_rel(name):
    """Return a normalized relative path or None when the zip entry is unsafe."""
    if not name or "\\" in name or name.startswith("/") or ":" in name:
        return None
    parts = [p for p in name.split("/") if p not in ("", ".")]
    if not parts or any(p == ".." for p in parts):
        return None
    return "/".join(parts)


def is_allowed(rel):
    if rel in ("BananaTube.sh", "media/box/BananaTube.png"):
        return True
    if rel.startswith("BananaTube/"):
        return True
    return False


def is_executable(rel):
    return (
        rel.endswith(".sh")
        or rel == "BananaTube/bin/bananatube"
        or rel in ("BananaTube/tools/yt-dlp", "BananaTube/tools/qjs", "BananaTube/tools/apply-update.py",
                   "BananaTube/tools/extract_fast.py")
    )


def replace_file(src, dst):
    tmp = dst + ".bt-new"
    shutil.copyfile(src, tmp)
    os.chmod(tmp, 0o755 if dst.endswith(".sh") else 0o644)
    os.replace(tmp, dst)


def cleanup_pending(update_dir):
    for n in ("pending.zip", "pending.zip.tmp", "pending.sha256", "pending.sha256.tmp",
              "pending.ver", "pending.ver.tmp"):
        try:
            os.unlink(os.path.join(update_dir, n))
        except OSError:
            pass


def remove_tree(path):
    if os.path.isdir(path):
        shutil.rmtree(path, ignore_errors=True)
    elif os.path.exists(path):
        try:
            os.unlink(path)
        except OSError:
            pass


def restart_launch(target):
    launch = os.path.join(target, "launch.sh")
    if not os.path.exists(launch):
        return False
    try:
        os.unlink(__file__)
    except Exception:
        pass
    try:
        os.execv("/bin/bash", ["/bin/bash", launch])
    except Exception:
        return False
    return True


def apply_update(target, update_dir, state_dir):
    target = os.path.abspath(target)
    ports = os.path.dirname(target)
    zip_path = os.path.join(update_dir, "pending.zip")
    sha_path = os.path.join(update_dir, "pending.sha256")
    ver_path = os.path.join(update_dir, "pending.ver")

    if not (os.path.isfile(zip_path) and os.path.isfile(sha_path)):
        log(state_dir, "no staged update found")
        return "no-pending"

    want = ""
    try:
        with open(sha_path, "r", encoding="utf-8", errors="ignore") as f:
            for c in f.read():
                if c in "0123456789abcdefABCDEF" and len(want) < 64:
                    want += c.lower()
                elif want:
                    break
    except Exception as e:
        log(state_dir, "cannot read pending.sha256: %s" % e)
        cleanup_pending(update_dir)
        return "failed"

    if len(want) != 64:
        log(state_dir, "staged checksum is invalid; update skipped")
        cleanup_pending(update_dir)
        return "failed"

    try:
        got = sha256_file(zip_path)
    except Exception as e:
        log(state_dir, "cannot hash staged zip: %s" % e)
        cleanup_pending(update_dir)
        return "failed"
    if got != want:
        log(state_dir, "checksum mismatch; staged update discarded (nothing changed)")
        cleanup_pending(update_dir)
        return "failed"

    pending_ver = ""
    try:
        with open(ver_path, "r", encoding="utf-8", errors="ignore") as f:
            pending_ver = f.read().strip()
    except Exception:
        pass

    tmp = os.path.join(ports, ".bananatube-update-%d" % os.getpid())
    backup = os.path.join(ports, "BananaTube.old")
    remove_tree(tmp)
    os.makedirs(tmp, exist_ok=True)
    new_version = ""
    try:
        with zipfile.ZipFile(zip_path) as z:
            infos = z.infolist()
            if len(infos) > MAX_ENTRIES:
                raise ValueError("too many entries")
            total = 0
            seen = set()
            for info in infos:
                if info.is_dir():
                    continue
                mode = (info.external_attr >> 16) & 0xFFFF
                if (mode & 0o170000) == 0o120000:
                    raise ValueError("symlink entry not allowed")
                rel = safe_rel(info.filename)
                if rel is None or not is_allowed(rel) or rel in seen:
                    raise ValueError("unexpected entry: %r" % info.filename)
                seen.add(rel)
                if info.file_size < 0 or info.file_size > MAX_TOTAL_BYTES:
                    raise ValueError("entry too large")
                total += info.file_size
                if total > MAX_TOTAL_BYTES:
                    raise ValueError("update too large")
                dest = os.path.join(tmp, *rel.split("/"))
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                with z.open(info) as src, open(dest, "wb") as out:
                    shutil.copyfileobj(src, out, 1 << 20)
                os.chmod(dest, 0o755 if is_executable(rel) else 0o644)
            required = ("BananaTube/bin/bananatube", "BananaTube/launch.sh", "BananaTube/VERSION",
                        "BananaTube/tools/apply-update.py")
            for r in required:
                if r not in seen:
                    raise ValueError("missing required file: %s" % r)
            with open(os.path.join(tmp, "BananaTube", "VERSION"), "r", encoding="utf-8", errors="ignore") as f:
                new_version = f.read().strip()
            if pending_ver and new_version != pending_ver:
                raise ValueError("version mismatch")
            if not new_version or any(c not in "0123456789." for c in new_version):
                raise ValueError("invalid version")
    except Exception as e:
        log(state_dir, "staged update rejected: %s (nothing changed)" % e)
        remove_tree(tmp)
        cleanup_pending(update_dir)
        return "failed"

    # Swap the app folder, keeping the old one until the rename succeeded.
    try:
        remove_tree(backup)
        os.rename(target, backup)
        try:
            os.rename(os.path.join(tmp, "BananaTube"), target)
        except Exception:
            os.rename(backup, target)
            raise
        # Ports launcher and shelf picture live beside the folder.
        sh = os.path.join(tmp, "BananaTube.sh")
        if os.path.isfile(sh):
            replace_file(sh, os.path.join(ports, "BananaTube.sh"))
        icon = os.path.join(tmp, "media", "box", "BananaTube.png")
        if os.path.isfile(icon):
            box = os.path.join(ports, "media", "box")
            os.makedirs(box, exist_ok=True)
            replace_file(icon, os.path.join(box, "BananaTube.png"))
        remove_tree(backup)
    except Exception as e:
        log(state_dir, "install failed: %s (previous version kept)" % e)
        remove_tree(tmp)
        cleanup_pending(update_dir)
        if not os.path.exists(target) and os.path.exists(backup):
            try:
                os.rename(backup, target)
            except Exception:
                pass
        return "failed"

    remove_tree(tmp)
    cleanup_pending(update_dir)
    log(state_dir, "installed BananaTube %s (sha256 %s)" % (new_version, got))
    return "ok"


def main():
    if len(sys.argv) != 4:
        sys.stderr.write("usage: apply-update.py <app-dir> <update-dir> <state-dir>\n")
        return 2
    target, update_dir, state_dir = sys.argv[1], sys.argv[2], sys.argv[3]
    try:
        os.chdir("/tmp")
    except Exception:
        pass
    try:
        os.makedirs(state_dir, exist_ok=True)
    except Exception:
        pass
    try:
        result = apply_update(target, update_dir, state_dir)
    except Exception as e:
        log(state_dir, "unexpected error: %s" % e)
        cleanup_pending(update_dir)
        result = "failed"
    # Whether it installed or not, start BananaTube again from whatever launch.sh is in place.
    if not restart_launch(target):
        sys.stderr.write("apply-update: cannot restart: %s/launch.sh missing\n" % target)
        return 1
    return 0 if result == "ok" else 1


if __name__ == "__main__":
    sys.exit(main())
