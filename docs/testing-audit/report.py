import sys, json, collections, subprocess
res = json.load(open(sys.argv[1])); tests = [l.rstrip('\n') for l in open(sys.argv[2]) if l.strip()]
k = collections.defaultdict(set)
for i, r in enumerate(res):
    broad = len(r['fails']) > 0.8 * len(tests) and len(tests) > 4
    for t in r['fails']: k[t].add((i, broad))
print('NEVER FAILED:'); [print('   ', t) for t in tests if not k.get(t)]
print('ONLY FAILED WHEN NEARLY ALL DID:'); [print('   ', t) for t in tests if k.get(t) and all(b for _, b in k[t])]
g = collections.defaultdict(list)
for t in tests:
    s = frozenset(i for i, b in k.get(t, ()) if not b)
    if s: g[s].append(t)
print('SAME KILLS:'); [print('   ', len(s), ts) for s, ts in g.items() if len(ts) > 1]
print('UNKNOWN NAMES:', [t for t in k if t not in tests][:8])
