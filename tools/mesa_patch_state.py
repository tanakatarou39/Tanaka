#!/usr/bin/env python3
"""Apply mesa-patches/*.patch to a Mesa tree, idempotently and never halfway.

Later patches may change files that earlier ones created (e.g. 0004 edits a
file 0001 adds), so "does this patch reverse cleanly?" cannot be asked of each
patch alone. Instead copy every file the patches touch into a scratch tree,
undo the patches newest-first there to find which are applied, then apply the
missing ones in order, each only after a forward dry run passes.

Usage: mesa_patch_state.py MESA_SRC PATCH...
"""
import os, re, shutil, subprocess, sys, tempfile

def files_of(patch):
    out = set()
    for line in open(patch, encoding='utf-8', errors='replace'):
        m = re.match(r'^(?:---|\+\+\+) [ab]/(\S+)', line)
        if m:
            out.add(m.group(1))
    return out

def run_patch(tree, patch, *flags):
    with open(patch, 'rb') as f:
        r = subprocess.run(['patch', '-d', tree, '-p1', '-s', '-f', '--no-backup-if-mismatch', *flags],
                           stdin=f, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return r.returncode == 0, r.stdout.decode(errors='replace')

def main():
    mesa, patches = sys.argv[1], sys.argv[2:]
    touched = set().union(*(files_of(p) for p in patches)) if patches else set()
    applied = [False] * len(patches)
    with tempfile.TemporaryDirectory() as tmp:
        for rel in touched:
            src = os.path.join(mesa, rel)
            if os.path.isfile(src):
                os.makedirs(os.path.dirname(os.path.join(tmp, rel)), exist_ok=True)
                shutil.copy2(src, os.path.join(tmp, rel))
        for i in reversed(range(len(patches))):
            ok, _ = run_patch(tmp, patches[i], '-R', '--dry-run')
            if ok:
                run_patch(tmp, patches[i], '-R')
                applied[i] = True
    # applied patches must be a prefix; anything else means a hand-edited tree
    first_missing = applied.index(False) if False in applied else len(patches)
    if any(applied[first_missing:]):
        late = [os.path.basename(p) for p, a in zip(patches, applied) if a][first_missing:]
        sys.exit(f"error: patches applied out of order ({', '.join(late)}); restore the Mesa tree")
    for p in patches[first_missing:]:
        ok, out = run_patch(mesa, p, '--dry-run')
        if not ok:
            sys.exit(f"error: {os.path.basename(p)} does not apply (nothing changed):\n{out}")
        ok, out = run_patch(mesa, p)
        if not ok:
            sys.exit(f"error: {os.path.basename(p)} failed after a clean dry run:\n{out}")
        print(f"applied {os.path.basename(p)}")

main()
