#!/usr/bin/env python3
"""Monta uma variante do data root com shaders SPIR-V transformados, sem tocar nos originais.

O runtime le <data root>/spirv/<hash>.spv e o resto (extract/, analysis/, user/...) do mesmo data root. A variante e uma pasta com
atalhos para tudo do original, exceto spirv/, que tem atalhos para os .spv originais e arquivos novos para os transformados.
Rode o jogo com NX_DATA_ROOT=<variante> (tools/auto_bench.py --data-root).

  python tools/spirv_variant.py --name opt4 --opt=-O --hashes d77107f02d421836,d92f0b4907b663ba
  python tools/spirv_variant.py --name optall --opt=-O --all [--jobs 6]
  python tools/spirv_variant.py --name relax --opt="-O --relax-float-ops" --all

Saida: private/castlevania-full-var/<name>/. Cada .spv transformado e validado com spirv-val; o que falhar fica como o original.
Nada disto vai para o git (private/).
"""
import argparse
import concurrent.futures
import glob
import os
import shlex
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = os.path.join(ROOT, 'private/castlevania-full')


def transform(args):
    src, dst, opt = args
    r = subprocess.run(['spirv-opt'] + shlex.split(opt) + [src, '-o', dst], capture_output=True, text=True)
    if r.returncode != 0:
        return src, 'opt: ' + r.stderr.strip()[:120]
    v = subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', dst], capture_output=True, text=True)
    if v.returncode != 0:
        os.remove(dst)
        return src, 'val: ' + v.stderr.strip()[:120]
    return src, None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--name', required=True)
    ap.add_argument('--opt', default='-O', help='opcoes do spirv-opt')
    ap.add_argument('--hashes', help='lista separada por virgulas; padrao: nenhum (use --all)')
    ap.add_argument('--all', action='store_true')
    ap.add_argument('--jobs', type=int, default=6)
    a = ap.parse_args()
    out = os.path.join(ROOT, 'private/castlevania-full-var', a.name)
    os.makedirs(os.path.join(out, 'spirv'), exist_ok=True)
    for item in os.listdir(BASE):  # atalhos para tudo, exceto o que e por rodada
        if item in ('spirv', 'frames', 'bench', 'build', 'build-v3', 'build-android', 'gen', 'profile.txt'):
            continue
        link = os.path.join(out, item)
        if not os.path.lexists(link):
            os.symlink(os.path.join(BASE, item), link)
    hashes = {os.path.basename(f)[:-4] for f in glob.glob(os.path.join(BASE, 'spirv', '*.spv'))}
    chosen = hashes if a.all else set((a.hashes or '').split(','))
    jobs = []
    for f in os.listdir(os.path.join(BASE, 'spirv')):
        link = os.path.join(out, 'spirv', f)
        if os.path.lexists(link):
            os.remove(link)
        h = f[:-4] if f.endswith('.spv') else None
        if h in chosen:
            jobs.append((os.path.join(BASE, 'spirv', f), link, a.opt))
        else:
            os.symlink(os.path.join(BASE, 'spirv', f), link)
    failed = []
    with concurrent.futures.ProcessPoolExecutor(a.jobs) as ex:
        for src, err in ex.map(transform, jobs):
            if err:
                failed.append((src, err))
                os.symlink(src, os.path.join(out, 'spirv', os.path.basename(src)))  # volta ao original
    print(f'{a.name}: {len(jobs) - len(failed)} shaders transformados com "{a.opt}", {len(failed)} falharam (ficam originais) -> {out}')
    for src, err in failed[:8]:
        print('  falhou', os.path.basename(src), err)


if __name__ == '__main__':
    main()
