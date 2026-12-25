import real from 'node:assert/strict';
const where = () => { const l = new Error().stack.split('\n').find(x => /\.soft\.mjs:\d+/.test(x)); return 'L' + (l ? /\.soft\.mjs:(\d+)/.exec(l)[1] : '?'); };
const note = (at, e) => { console.log('SOFT ' + at); process.exitCode = 1; };
const wrap = f => (...a) => { const at = where(); try { const r = f(...a); return r instanceof Promise ? r.catch(e => note(at, e)) : r; } catch (e) { note(at, e); } };
const soft = wrap(real); for (const k of Object.keys(real)) soft[k] = typeof real[k] === 'function' ? wrap(real[k]) : real[k];
process.on('uncaughtException', e => { console.log('SOFT CRASH'); process.exit(1); });
export default soft;
