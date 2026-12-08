#!/usr/bin/env python3
"""Nomes gerenciados (C#) para as funcoes recompiladas `main_<deslocamento>`.

O Il2CppDumper le o NSO + global-metadata.dat e escreve script.json (endereco -> metodo) e dump.cs (tipo -> assembly).
As funcoes do codigo gerado chamam-se main_%08x com o mesmo deslocamento, entao basta cruzar.

  python tools/il2cpp_names.py build  <script.json> <dump.cs> <names.tsv>
  python tools/il2cpp_names.py lifted <gen/main> <names.tsv> [--top 30]
  python tools/il2cpp_names.py lookup <names.tsv> <main_01b488f0 | 0x1b488f0> ...

Entradas e saidas ficam em private/ (nao versionadas): derivam do jogo. Estudo: docs/castlevania/studies/il2cpp-names.md
"""
import argparse
import collections
import glob
import json
import os
import re


def norm(cls):
    """Remove os argumentos genericos (aninhados): `List<Foo<Bar>>` e `List<T>` viram `List<>`."""
    out, depth = [], 0
    for ch in cls:
        if ch == '<':
            if depth == 0:
                out.append('<>')
            depth += 1
        elif ch == '>':
            depth = max(depth - 1, 0)
        elif depth == 0:
            out.append(ch)
    return ''.join(out)


def load_images(dump_path):
    """Assembly de cada tipo: `// Image N: nome - indice-do-primeiro-tipo` e `// TypeDefIndex: N` nas declaracoes."""
    starts, classes = [], {}
    ns = ''
    with open(dump_path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = re.match(r'// Image \d+: (\S+) - (\d+)', line)
            if m:
                starts.append((int(m.group(2)), m.group(1)))
                continue
            if line.startswith('// Namespace:'):
                ns = line.split(':', 1)[1].strip()
                continue
            m = re.search(r'^(?:\[[^\]]*\]\s*)*(?:public|internal|private|protected|sealed|abstract|static|\s)*'
                          r'(?:class|struct|enum|interface)\s+([^\s:<{]+(?:<[^>]*>)?)[^/]*// TypeDefIndex: (\d+)', line)
            if m:
                classes[norm((ns + '.' if ns else '') + m.group(1))] = int(m.group(2))
    starts.sort()
    def image_of(idx):
        name = starts[0][1]
        for s, n in starts:
            if s <= idx:
                name = n
            else:
                break
        return name
    return {c: image_of(i) for c, i in classes.items()}


def build(script_json, dump_cs, out):
    meth = json.load(open(script_json))['ScriptMethod']
    img = load_images(dump_cs)
    n = unk = 0
    with open(out, 'w') as o:
        for m in sorted(meth, key=lambda x: x['Address']):
            cls, _, name = m['Name'].partition('$$')
            asm = img.get(norm(cls), '?')
            unk += asm == '?'
            o.write('%08x\t%s\t%s\t%s\n' % (m['Address'], asm, cls, name))
            n += 1
    print('%d metodos; %d sem assembly identificado (%.1f%%) -> %s' % (n, unk, 100 * unk / max(n, 1), out))


def read_names(tsv):
    names = {}
    for line in open(tsv):
        a, asm, cls, name = line.rstrip('\n').split('\t')
        names[int(a, 16)] = (asm, cls, name)
    return names


def label(names, key):
    """main_01b488f0 / 0x1b488f0 / endereco -> 'Classe.Metodo [assembly]' ou None."""
    if isinstance(key, str):
        key = int(key.replace('main_', '').replace('0x', ''), 16)
    n = names.get(key)
    return '%s.%s [%s]' % (n[1], n[2], n[0].replace('.dll', '')) if n else None


def lifted(gen_dir, tsv, top):
    names = read_names(tsv)
    size = {}
    for f in glob.glob(os.path.join(gen_dir, 'code_*.cpp')):
        cur = None
        for line in open(f, encoding='utf-8', errors='ignore'):
            m = re.match(r'void main_([0-9a-fA-F]{8})\(', line)
            if m:
                cur = int(m.group(1), 16)
                size[cur] = 0
            elif cur is not None:
                if line.startswith('}'):
                    cur = None  # fim do corpo; o que vem depois (tabelas, helpers) nao e da funcao
                else:
                    size[cur] += 1
    named = {a: n for a, n in names.items() if a in size}
    print('funcoes recompiladas: %d | com nome gerenciado: %d (%.1f%%) | linhas C++: %d (nomeadas: %d, %.1f%%)' % (
        len(size), len(named), 100 * len(named) / len(size), sum(size.values()),
        sum(size[a] for a in named), 100 * sum(size[a] for a in named) / sum(size.values())))
    by_asm = collections.defaultdict(lambda: [0, 0])
    for a, (asm, _, _) in named.items():
        by_asm[asm][0] += 1
        by_asm[asm][1] += size[a]
    print('\nPor assembly (funcoes, linhas C++):')
    for asm, (c, l) in sorted(by_asm.items(), key=lambda x: -x[1][1])[:15]:
        print('  %-52s %6d %9d' % (asm, c, l))
    by_cls = collections.defaultdict(lambda: [0, 0])
    for a, (asm, cls, _) in named.items():
        by_cls[(asm, cls)][0] += 1
        by_cls[(asm, cls)][1] += size[a]
    print('\nClasses com mais codigo recompilado:')
    for (asm, cls), (c, l) in sorted(by_cls.items(), key=lambda x: -x[1][1])[:top]:
        print('  %7d linhas %5d funcoes  %s [%s]' % (l, c, cls, asm.replace('.dll', '')))
    print('\nMaiores funcoes nomeadas:')
    for a in sorted(named, key=lambda a: -size[a])[:top]:
        print('  %7d linhas  main_%08x  %s' % (size[a], a, label(names, a)))


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build'); b.add_argument('script_json'); b.add_argument('dump_cs'); b.add_argument('out')
    l = sub.add_parser('lifted'); l.add_argument('gen_dir'); l.add_argument('names'); l.add_argument('--top', type=int, default=30)
    k = sub.add_parser('lookup'); k.add_argument('names'); k.add_argument('addr', nargs='+')
    a = ap.parse_args()
    if a.cmd == 'build':
        build(a.script_json, a.dump_cs, a.out)
    elif a.cmd == 'lifted':
        lifted(a.gen_dir, a.names, a.top)
    else:
        names = read_names(a.names)
        for x in a.addr:
            print(x, '->', label(names, x) or '(sem nome gerenciado)')


if __name__ == '__main__':
    main()
