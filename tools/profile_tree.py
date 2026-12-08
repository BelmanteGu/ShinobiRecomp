#!/usr/bin/env python3
"""Perfil do amostrador interno (profile.txt) agregado por funcao propria e por quem a chamou, com nomes de C#.

Cada linha do profile.txt: `tid guest_lr frame...` (frames `self:<offset>` no executavel, `lib:<offset>` fora). O primeiro
frame `self` e a funcao recompilada (ou do runtime) em execucao; guest_lr e o endereco de retorno guest dela, ou seja, o
CHAMADOR. Sem pilha completa, "por chamador" e uma atribuicao de um nivel.

  python tools/profile_tree.py <profile.txt> <executavel com simbolos> [--names names.tsv] [--tid N] [--top 30]

Nomes: tools/il2cpp_names.py build ... (metodo gerenciado -> Classe.Metodo [assembly]).
"""
import argparse
import bisect
import collections
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

BASES = {'main': 0x4000000000, 'sdk': 0x4010000000}


def load_symbols(exe):
    out = subprocess.run(['nm', '-n', '-C', '--defined-only', exe], capture_output=True, text=True).stdout
    syms = []
    for line in out.splitlines():
        p = line.split(None, 2)
        if len(p) == 3 and p[1] in 'tTwW':
            syms.append((int(p[0], 16), p[2]))
    return [a for a, _ in syms], syms


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('profile')
    ap.add_argument('exe')
    ap.add_argument('--names')
    ap.add_argument('--tid')
    ap.add_argument('--top', type=int, default=30)
    a = ap.parse_args()
    names = None
    if a.names:
        import il2cpp_names
        names = il2cpp_names.read_names(a.names)
    rows = [l.split() for l in open(a.profile) if l[:1].isdigit()]
    per_tid = collections.Counter(r[0] for r in rows)
    tid = a.tid or per_tid.most_common(1)[0][0]
    mine = [r for r in rows if r[0] == tid]
    print(f'threads: ' + ', '.join(f'{t}={n}' for t, n in per_tid.most_common(6)) + f'  | analisando {tid}: {len(mine)} amostras')
    addrs, syms = load_symbols(a.exe)

    def host_name(off):
        i = bisect.bisect_right(addrs, off) - 1
        return syms[i][1] if i >= 0 else '?'

    def label(fn):  # 'main_00D3E530(nx::CPU&)' -> nome gerenciado, ou o proprio
        m = re.match(r'(main|sdk)_([0-9A-F]{8})', fn)
        if not m:
            return fn[:70], 'runtime/host'
        if m.group(1) == 'sdk':
            return fn.split('(')[0], 'sdk'
        v = names.get(int(m.group(2), 16)) if names else None
        return (f'{v[1]}.{v[2]} [{v[0].replace(".dll", "")}]'[:110], 'C#') if v else (fn.split('(')[0], 'nativo main')

    # funcoes guest ordenadas, para achar a que contem um endereco de retorno
    guest = {}
    for mod in BASES:
        lst = sorted((int(m.group(1), 16), n) for _, n in syms for m in [re.match(mod + r'_([0-9A-F]{8})', n)] if m)
        guest[mod] = ([x for x, _ in lst], [n for _, n in lst])

    def caller_name(lr):
        for mod, base in BASES.items():
            off = lr - base
            if 0 <= off < 0x10000000:
                xs, ns = guest[mod]
                i = bisect.bisect_right(xs, off) - 1
                if i >= 0:
                    return ns[i]
        return None

    selfc, callerc, kind = collections.Counter(), collections.Counter(), collections.Counter()
    for r in mine:
        fr = r[2] if len(r) > 2 else ''
        lb, _, off = fr.partition(':')
        if lb != 'self':
            kind['biblioteca externa'] += 1
            selfc[f'[{lb}]'] += 1
            continue
        fn = host_name(int(off, 16))
        name, k = label(fn)
        kind[k] += 1
        selfc[name] += 1
        lr = int(r[1], 16) if len(r) > 1 and r[1] else 0
        c = caller_name(lr) if lr else None
        if c:
            callerc[label(c)[0]] += 1
    tot = len(mine)
    print('\npor tipo:', ', '.join(f'{k} {100 * v / tot:.1f}%' for k, v in kind.most_common()))
    print(f'\n== funcoes com mais tempo PROPRIO (top {a.top})')
    for n, v in selfc.most_common(a.top):
        print(f'{100 * v / tot:5.1f}%  {n}')
    print(f'\n== quem CHAMOU o codigo em execucao (atribuicao de um nivel, top {a.top})')
    for n, v in callerc.most_common(a.top):
        print(f'{100 * v / tot:5.1f}%  {n}')


if __name__ == '__main__':
    main()
