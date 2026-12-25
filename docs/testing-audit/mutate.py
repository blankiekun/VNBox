"""Breaks one line of a source at a time and records which tests notice.
mutate.py ROOT OUT.json --src FILE[:from-to] ... --n N --workers W --mode tap|soft|unittest -- CMD..."""
import argparse, collections, concurrent.futures as cf, json, os, queue, random, re, shutil, subprocess, sys, tempfile
p = argparse.ArgumentParser(); p.add_argument('root'); p.add_argument('out'); p.add_argument('--src', nargs='+'); p.add_argument('--n', type=int, default=300)
p.add_argument('--workers', type=int, default=4); p.add_argument('--mode', default='tap'); p.add_argument('--dirs', nargs='+', default=['project/emscripten', 'source', 'include', 'platform'])
p.add_argument('--timeout', type=int, default=20)
i = sys.argv.index('--'); a = p.parse_args(sys.argv[1:i]); cmd = sys.argv[i + 1:]
SWAPS = [(r'===', '!=='), (r'!==', '==='), (r'(?<![=!<>])==(?!=)', '!='), (r'!=(?!=)', '=='), (r'<=', '>'), (r'>=', '<'), (r'(?<=\s)<(?=\s)', '>='), (r'(?<=\s)>(?=\s)', '<='),
  (r'&&', '||'), (r'\|\|', '&&'), (r'\btrue\b', 'false'), (r'\bfalse\b', 'true'), (r'\bTrue\b', 'False'), (r'\bFalse\b', 'True'), (r'(?<=\s)\+(?=\s)', '-'), (r'(?<=\s)-(?=\s)', '+'),
  (r'\breturn [^;{}]+;', 'return;'), (r'\bif \(', 'if (!'), (r'\bnot in\b', 'in'), (r'\bif not\b', 'if'), (r'(?<![\w.])0(?![\w.])', '1'), (r'(?<![\w.])1(?![\w.])', '2')]
def mutants(rel, lo, hi):
    lines = open(os.path.join(a.root, rel), encoding='utf-8', newline='').read().split('\n')
    for n, line in enumerate(lines, 1):
        s = line.strip()
        if not lo <= n <= hi or not s or s.startswith(('//', '#', '*', '/*', 'import ', '"""')): continue
        code = line.split(' // ')[0]
        for pat, new in SWAPS:
            for m in re.finditer(pat, code):
                text = line[:m.start()] + (new if new != 'if (!' else 'if (!!') + line[m.end():]
                if new == 'if (!': text = line[:m.start()] + 'if (0 && ' + line[m.end():]
                yield (rel, n, line, text)
        if s.endswith(';') and not re.match(r'(var|let|const|return|function|class|static|})\b', s) and code.count('(') == code.count(')') and code.count('{') == code.count('}'):
            yield (rel, n, line, line[:len(line) - len(line.lstrip())] + ';')
allm = []
for s in a.src:
    m = re.fullmatch(r'(.*?)(?::(\d+)-(\d+))?', s); allm += list(mutants(m[1], int(m[2] or 1), int(m[3] or 10**9)))
random.seed(1); random.shuffle(allm); chosen = allm[:a.n]
base = tempfile.mkdtemp(prefix='mut-'); q = queue.Queue()
for w in range(a.workers):
    d = f'{base}/{w}'
    for x in a.dirs:
        shutil.copytree(f'{a.root}/{x}', f'{d}/{x}', ignore=shutil.ignore_patterns('Build', '__pycache__', '.git'), symlinks=True)
    q.put(d)
def run(d):
    try: r = subprocess.run(cmd, cwd=d, capture_output=True, text=True, timeout=a.timeout, env={**os.environ, 'PYTHONDONTWRITEBYTECODE': '1'})
    except subprocess.TimeoutExpired: return None, ['TIMEOUT']
    o = r.stdout + r.stderr
    if a.mode == 'tap': f = [re.sub(r' # .*', '', m) for m in re.findall(r'^\s*not ok \d+ - (.*)$', o, re.M)]
    elif a.mode == 'soft': f = re.findall(r'^SOFT (\S+)', o, re.M)
    else: f = [m for m in re.findall(r'^(?:FAIL|ERROR): (\S+ \(\S+\))', o, re.M)]
    return r.returncode, sorted(set(f))
def one(m):
    d = q.get()
    try:
        rel, n, old, new = m; f = f'{d}/{rel}'; src = open(f, encoding='utf-8', newline='').read(); L = src.split('\n'); L[n - 1] = new
        open(f, 'w', encoding='utf-8', newline='').write('\n'.join(L))
        try: code, fails = run(d)
        finally: open(f, 'w', encoding='utf-8', newline='').write(src)
        return {'file': rel, 'line': n, 'old': old.strip()[:160], 'new': new.strip()[:160], 'code': code, 'fails': fails}
    finally: q.put(d)
d = q.get(); code, fails = run(d); q.put(d)
if code: sys.exit(f'baseline fails: {code} {fails}')
with cf.ThreadPoolExecutor(a.workers) as ex: res = list(ex.map(one, chosen))
shutil.rmtree(base); json.dump(res, open(a.out, 'w'), ensure_ascii=False)
killed = [r for r in res if r['code'] != 0]; print(f'{os.path.basename(a.out)}: {len(allm)} possible, {len(res)} run, {len(killed)} noticed')
