#!/usr/bin/env python3
"""check_align.py -- static System V AMD64 stack-alignment checker.

Scans a native assembly file produced by the Vatric x86-64 backend and reports
every `call` instruction that executes with rsp not 16-byte aligned. A linear
scan is fooled by branches, so this does a proper CFG-based mod-16 dataflow:

  * The function entry has rsp % 16 == 8 (the caller's `call` pushed an 8-byte
    return address, having aligned rsp to 0 first).
  * push / pop / sub rsp,imm / add rsp,imm move the offset by 8 or imm.
  * At every `call`, rsp % 16 must be 0.
  * Blocks are split at labels and at control-flow instructions; offsets are
    merged at join points (a mismatch is itself reported as an inconsistency).

Usage:  python3 scripts/check_align.py <file.s> [...]
Exit:   0 if every reachable call site is aligned, 1 otherwise.
"""

import re
import sys

LABEL_RE = re.compile(r'^([A-Za-z_.][\w.$]*):\s*$')
PUSH_RE = re.compile(r'^\s*push\s+')
POP_RE = re.compile(r'^\s*pop\s+')
SUB_RSP_RE = re.compile(r'^\s*sub\s+rsp\s*,\s*(\d+)\s*$')
ADD_RSP_RE = re.compile(r'^\s*add\s+rsp\s*,\s*(\d+)\s*$')
CALL_RE = re.compile(r'^\s*call\s+')
BRANCH_RE = re.compile(r'^\s*(j\w+|loop)\s+')
UNCOND = {'jmp'}
ENDERS = {'ret', 'retq'}


def is_function_label(line):
    m = LABEL_RE.match(line)
    return bool(m) and not m.group(1).startswith('.')


def blocks_of(lines):
    """Split a function body into basic blocks. Returns list of blocks, each a
    dict {label, insns, edges:[(kind,target)]}."""
    blocks = []
    cur = {'label': None, 'insns': []}
    pending_label = None

    def flush():
        blocks.append(cur)

    for raw in lines:
        line = raw.rstrip('\n')
        stripped = line.strip()
        if stripped == '' or stripped.startswith('#'):
            continue
        m = LABEL_RE.match(line)
        if m:
            # start a new block at this label
            if cur['insns'] or cur['label'] is not None:
                flush()
                cur = {'label': None, 'insns': []}
            cur['label'] = m.group(1)
            continue
        cur['insns'].append(stripped)
        # end the block right after a control-flow instruction
        if BRANCH_RE.match(stripped) or stripped.split()[0] in ENDERS or stripped == 'leave':
            flush()
            cur = {'label': None, 'insns': []}
    if cur['insns'] or cur['label'] is not None:
        flush()
    return blocks


def analyse_function(name, body_lines, violations, inconsistent):
    blocks = blocks_of(body_lines)
    if not blocks:
        return
    # index blocks by their leading label (None for the entry block)
    label_to_block = {}
    for b in blocks:
        if b['label'] is not None:
            label_to_block[b['label']] = b

    # dataflow: block -> offset at its start (mod 16)
    entry = blocks[0]
    entry_off = {}
    entry_off[id(entry)] = 8  # rsp%16 at function entry
    work = [(entry, 8)]
    seen = set()
    while work:
        blk, off_in = work.pop()
        key = (id(blk), off_in)
        if key in seen:
            continue
        seen.add(key)
        prev_off = entry_off.get(id(blk))
        if prev_off is not None and prev_off != off_in:
            inconsistent.append((name, blk['label'], prev_off, off_in))
            continue
        entry_off[id(blk)] = off_in

        cur = off_in
        edges = []  # (target_label, offset) or ('fall', offset) or ('uncond', off)
        terminated = False
        for ins in blk['insns']:
            if SUB_RSP_RE.match(ins):
                cur = (cur - int(SUB_RSP_RE.match(ins).group(1))) % 16
            elif ADD_RSP_RE.match(ins):
                cur = (cur + int(ADD_RSP_RE.match(ins).group(1))) % 16
            elif PUSH_RE.match(ins):
                cur = (cur - 8) % 16
            elif POP_RE.match(ins):
                cur = (cur + 8) % 16
            elif ins == 'leave':
                cur = (8) % 16  # rsp=rbp (0), pop rbp -> rsp%16==8; no calls after
            if CALL_RE.match(ins):
                if cur % 16 != 0:
                    violations.append((name, blk['label'], ins, cur))
            m = BRANCH_RE.match(ins)
            if m:
                op = m.group(1)
                target = ins.split()[1]
                if op in UNCOND:
                    edges = [('jmp', target, cur)]
                else:
                    edges = [('cond', target, cur), ('fall', None, cur)]
                terminated = True
                break
            if ins.split()[0] in ENDERS:
                terminated = True
                break
        if not terminated:
            edges = [('fall', None, cur)]

        # follow edges to blocks
        for kind, target, off in edges:
            nb = None
            if kind in ('jmp', 'cond'):
                nb = label_to_block.get(target)
                if nb is None:
                    continue  # external / data label: stop
            else:  # fallthrough
                nb = next_block(blocks, blk)
            if nb is not None:
                work.append((nb, off))


def next_block(blocks, blk):
    try:
        i = blocks.index(blk)
    except ValueError:
        return None
    if i + 1 < len(blocks):
        return blocks[i + 1]
    return None


def split_functions(lines):
    funcs = []
    cur_name = None
    cur_body = []
    for line in lines:
        if is_function_label(line):
            if cur_name is not None:
                funcs.append((cur_name, cur_body))
            cur_name = LABEL_RE.match(line).group(1)
            cur_body = []
        elif cur_name is not None:
            cur_body.append(line)
    if cur_name is not None:
        funcs.append((cur_name, cur_body))
    return funcs


def main(argv):
    files = argv[1:]
    if not files:
        print("usage: check_align.py <file.s> [...]", file=sys.stderr)
        return 2
    total = 0
    for path in files:
        with open(path) as f:
            lines = f.readlines()
        funcs = split_functions(lines)
        violations = []
        inconsistent = []
        for name, body in funcs:
            analyse_function(name, body, violations, inconsistent)
        total += len(violations)
        print(f"{path}: {len(funcs)} functions, "
              f"{len(violations)} misaligned call site(s), "
              f"{len(inconsistent)} CFG offset conflict(s)")
        for (fn, lbl, ins, off) in violations[:20]:
            where = lbl if lbl else "entry"
            print(f"  VIOLATION {fn} [{where}] rsp%16={off} at: {ins}")
        for (fn, lbl, a, b) in inconsistent[:10]:
            where = lbl if lbl else "entry"
            print(f"  CONFLICT  {fn} [{where}] offsets {a} vs {b}")
    return 0 if total == 0 else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv))
