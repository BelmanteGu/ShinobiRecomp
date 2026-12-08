#!/usr/bin/env python3
"""Benchmark automatico do Castlevania no PC (Linux): o jogo "anda sozinho" e mede FPS e GPU ao longo do tempo.

Entrada automatica (a pedido do dono): segura D (RIGHT) e aperta Espaco (A) 5 vezes por segundo. No teclado do PC
Espaco = A e D = direita (runtime/src/platform_linux.cpp). Comeca com A segurado 3,5 s (a tela de primeiro idioma
exige segurar). Formato do runtime: NX_INPUT_SCRIPT="<segundos>:<botao>:<duracao>;..." (runtime/src/input_script.cpp).

  python tools/auto_bench.py private/castlevania-full/build/castlevania-full --tag base --gpu integrated --seconds 150
  python tools/auto_bench.py <binario> --tag x --env NX_GPU_PROFILE=3 --env NX_SKIP_FS=abcd...

Saida: private/castlevania-full/bench/<tag>.json (serie de FPS por janela de 10 s, GPU busy, CPU) e
private/castlevania-full/bench/<tag>/*.png (frames de amostra, para ver em que ponto do jogo o teste esta).
Abre a janela do jogo. Nada aqui vai para o git alem desta ferramenta.
Por padrao o jogo roda fixo nos nucleos P (taskset 0-7): numa CPU hibrida o escalonador as vezes poe a thread principal num
nucleo E e o fps da mesma cena varia ate 13% entre rodadas.
"""
import argparse
import glob
import json
import os
import re
import statistics
import subprocess
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, 'private/castlevania-full')


def make_script(seconds, start_walk=26, tap_every=0.2):
    items = ['15:A:3.5']
    t = 21.0
    while t < seconds:
        items.append(f'{t:.2f}:A:0.06')
        t += tap_every
    items.append(f'{start_walk}:RIGHT:{int(seconds)}')
    return ';'.join(items)


def parse_log(path):
    """Serie (tempo acumulado s, fps, gpu busy ms) por bloco de 60 frames."""
    rows, t, busy = [], 0.0, None
    for line in open(path, errors='ignore'):
        m = re.search(r'threads: game main \(tid \d+\) on a CPU (\d+)% of the time', line)
        if m and rows:
            rows[-1]['main'] = int(m.group(1))
        m = re.search(r'threads: replay\+present \(tid \d+\) on a CPU (\d+)% of the time', line)
        if m and rows:
            rows[-1]['rp'] = int(m.group(1))
        m = re.search(r'gpu busy: ([0-9.]+) ms/frame', line)
        if m:
            busy = float(m.group(1))
        m = re.search(r'per frame over 60: ([0-9.]+) fps, [0-9.]+ submits, replay ([0-9.]+) ms, submit \(encode\) [0-9.]+ ms, '
                      r'fence wait ([0-9.]+) ms', line)
        if m:
            fps = float(m.group(1))
            t += 60.0 / fps if fps > 0 else 0
            rows.append({'t': round(t, 1), 'fps': fps, 'replay_ms': float(m.group(2)), 'fence_ms': float(m.group(3)), 'gpu_busy_ms': busy})
    return rows


def windows(rows, width=10.0):
    out, cur, edge = [], [], width
    for r in rows:
        if r['t'] >= edge and cur:
            out.append({'t': edge, 'fps': round(statistics.median(x['fps'] for x in cur), 1),
                        'fence_ms': round(statistics.median(x['fence_ms'] for x in cur), 2),
                        'gpu_busy_ms': round(statistics.median(x['gpu_busy_ms'] for x in cur if x['gpu_busy_ms']), 2)
                        if any(x['gpu_busy_ms'] for x in cur) else None,
                        'main_cpu': statistics.median(x['main'] for x in cur if 'main' in x) if any('main' in x for x in cur) else None,
                        'replay_cpu': statistics.median(x['rp'] for x in cur if 'rp' in x) if any('rp' in x for x in cur) else None})
            cur, edge = [], edge + width
        cur.append(r)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('binary')
    ap.add_argument('--tag', required=True)
    ap.add_argument('--gpu', default='integrated')
    ap.add_argument('--seconds', type=int, default=150)
    ap.add_argument('--fps', default='120', help='NX_TARGET_FPS (nao use 300: o jogo fica parado na primeira tela)')
    ap.add_argument('--frames-every', type=int, default=1200, help='NX_DUMP_FRAMES: um frame de amostra a cada N')
    ap.add_argument('--env', action='append', default=[], help='K=V extra')
    ap.add_argument('--profile-at', type=float, help='segundo em que pedir o amostrador interno (profile.txt)')
    ap.add_argument('--profile-secs', type=int, default=30)
    ap.add_argument('--cpus', default='0-7', help='taskset -c: fixa o jogo nos nucleos de desempenho (i5-12450HX: P = 0-7, E = 8-11; vazio: sem fixar)')
    ap.add_argument('--data-root', help='NX_DATA_ROOT alternativo (variantes de shaders, ver tools/spirv_variant.py)')
    a = ap.parse_args()
    root = os.path.abspath(a.data_root) if a.data_root else DATA
    out_dir = os.path.join(DATA, 'bench')
    os.makedirs(os.path.join(out_dir, a.tag), exist_ok=True)
    frames_dir = os.path.join(root, 'frames')
    os.makedirs(frames_dir, exist_ok=True)
    for f in glob.glob(os.path.join(frames_dir, '*.ppm')):
        os.remove(f)
    log = os.path.join(out_dir, a.tag + '.log')
    env = dict(os.environ)
    env.update({'NX_GPU': a.gpu, 'NX_MEM_LIMIT_GB': '6', 'NX_TARGET_FPS': a.fps, 'NX_PIPELINED': '2', 'NX_LOG': log,
                'NX_INPUT_SCRIPT': make_script(a.seconds), 'NX_DUMP_FRAMES': str(a.frames_every)})
    if a.data_root:
        env['NX_DATA_ROOT'] = root
    for kv in a.env:
        k, _, v = kv.partition('=')
        env[k] = v
    cmd = (['taskset', '-c', a.cpus] if a.cpus else []) + [os.path.join(ROOT, a.binary)]
    p = subprocess.Popen(cmd, cwd=ROOT, env=env, stdout=subprocess.DEVNULL,
                         stderr=open(os.path.join(out_dir, a.tag + '.stderr'), 'w'))
    start = time.time()
    asked = False
    while time.time() - start < a.seconds + 5 and p.poll() is None:
        if a.profile_at and not asked and time.time() - start >= a.profile_at:
            open(os.path.join(root, 'profile'), 'w').write(str(a.profile_secs))  # kernel_watch.cpp polls this file
            asked = True
        time.sleep(0.5)
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(25)
        except subprocess.TimeoutExpired:
            p.kill()
    prof = os.path.join(root, 'profile.txt')
    if a.profile_at and os.path.exists(prof):
        os.replace(prof, os.path.join(out_dir, a.tag + '.profile.txt'))
    rows = parse_log(log)
    # frames de amostra -> png (para olhar o jogo)
    for i, f in enumerate(sorted(glob.glob(os.path.join(frames_dir, '*.ppm')))[:12]):
        subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', f, os.path.join(out_dir, a.tag, f'frame{i:02d}.png')])
    w = windows(rows)
    steady = [r['fps'] for r in rows if r['t'] >= 40]
    late = [r for r in rows if r['t'] >= 100]  # gameplay scene (the route reaches it at ~100 s)
    main_late = [r['main'] for r in late if 'main' in r]
    summary = {'tag': a.tag, 'binary': a.binary, 'gpu': a.gpu, 'blocks': len(rows), 'windows': w,
               'fps_median_after_40s': round(statistics.median(steady), 1) if steady else None,
               'fps_p10_after_40s': round(sorted(steady)[len(steady) // 10], 1) if len(steady) > 10 else None,
               'fps_median_gameplay': round(statistics.median(r['fps'] for r in late), 1) if late else None,
               'main_cpu_median_gameplay': statistics.median(main_late) if main_late else None}
    json.dump(summary, open(os.path.join(out_dir, a.tag + '.json'), 'w'), indent=1)
    print(f"{a.tag}: fps mediano (apos 40 s) {summary['fps_median_after_40s']}, p10 {summary['fps_p10_after_40s']}, {len(rows)} blocos")
    print(f"gameplay (t >= 100 s): fps mediano {summary['fps_median_gameplay']}, CPU da thread principal {summary['main_cpu_median_gameplay']}%")
    print('janelas de 10 s (t, fps, espera GPU ms, GPU busy ms, CPU principal %, CPU replay %):')
    for x in w:
        print(f"  {x['t']:5.0f}s  {x['fps']:6.1f}  {x['fence_ms']:6.2f}  {x['gpu_busy_ms']}  {x['main_cpu']}  {x['replay_cpu']}")


if __name__ == '__main__':
    main()
