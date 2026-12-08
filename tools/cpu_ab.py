#!/usr/bin/env python3
"""A/B de CPU do jogo no PC (Linux): roda um binario com a mesma entrada e mede a CPU gasta numa janela estavel.

Metrica: segundos de CPU do processo (utime+stime, todas as threads) por segundo de relogio entre --from e --to
(padrao 70 s a 110 s: a cena 3D do barco e o dialogo). Com o jogo travado em 60 Hz, FPS nao muda: menos CPU = mais folga.

  python tools/cpu_ab.py private/castlevania-full/build/castlevania-full.base private/castlevania-full/build/castlevania-full
  python tools/cpu_ab.py <binario> [<binario> ...] [--runs 2] [--from 70 --to 110]

Limite: com a cena presa por GPU/60 Hz e threads que giram (spin), CPU do processo nao e medida limpa de trabalho; use uma
cena limitada por CPU (NX_TARGET_FPS=120) ou outro contador. Cada execucao abre a janela do jogo por ~2 minutos (GPU integrada, o proxy de celular fraco). Saida em private/.
"""
import argparse
import os
import re
import statistics
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLK = os.sysconf('SC_CLK_TCK')


def cpu_seconds(pid):
    try:
        f = open(f'/proc/{pid}/stat').read().rsplit(')', 1)[1].split()
        return (int(f[11]) + int(f[12])) / CLK  # utime + stime
    except OSError:
        return None


def run_once(binary, t0, t1, tag):
    env = dict(os.environ)
    env.setdefault('NX_GPU', 'integrated')
    env.setdefault('NX_MEM_LIMIT_GB', '6')
    env.setdefault('NX_INPUT_SCRIPT', '15:A:1;30:A:1;40:A:1;50:A:1;60:A:1')
    log = os.path.join(ROOT, f'private/castlevania-full/nx-ab-{tag}.log')
    env['NX_LOG'] = log
    err = open(os.path.join(ROOT, f'private/castlevania-full/stderr-ab-{tag}.log'), 'w')
    p = subprocess.Popen([os.path.join(ROOT, binary)], cwd=ROOT, env=env, stdout=subprocess.DEVNULL, stderr=err)
    start = time.time()
    a = b = None
    while time.time() - start < t1 + 3 and p.poll() is None:
        el = time.time() - start
        if a is None and el >= t0:
            a = (el, cpu_seconds(p.pid))
        if b is None and el >= t1:
            b = (el, cpu_seconds(p.pid))
        time.sleep(0.25)
    p.terminate()
    try:
        p.wait(20)
    except subprocess.TimeoutExpired:
        p.kill()
    if not (a and b and a[1] is not None and b[1] is not None):
        return None, []
    fps = [float(m.group(1)) for m in re.finditer(r'per frame over 60: ([0-9.]+) fps', open(log).read())]
    return (b[1] - a[1]) / (b[0] - a[0]), fps


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('binaries', nargs='+')
    ap.add_argument('--runs', type=int, default=1)
    ap.add_argument('--from', dest='t0', type=float, default=70)
    ap.add_argument('--to', dest='t1', type=float, default=110)
    a = ap.parse_args()
    results = {}
    for r in range(a.runs):  # intercalado (A B A B) para diluir deriva termica e carga de fundo
        for binary in a.binaries:
            tag = f'{os.path.basename(binary)}-{r}'
            cores, fps = run_once(binary, a.t0, a.t1, tag)
            print(f'{tag}: CPU {cores:.3f} nucleos' if cores else f'{tag}: falhou', f'| fps mediano {statistics.median(fps[-30:]):.1f}' if fps else '')
            sys.stdout.flush()
            if cores:
                results.setdefault(binary, []).append(cores)
    print()
    base = None
    for binary, v in results.items():
        m = statistics.mean(v)
        base = base or m
        print(f'{os.path.basename(binary):28s} media {m:.3f} nucleos  ({100 * (m / base - 1):+.1f}% vs o primeiro)  runs={["%.3f" % x for x in v]}')


if __name__ == '__main__':
    main()
