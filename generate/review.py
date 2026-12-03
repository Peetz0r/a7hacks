"""gen.py review: a page in the browser (served on this computer only) for going through what gen.py find
proposed (lettering.found.json), picture by picture: Sony's, as the list has it, as found. Each decision goes
straight into the list (pics/lettering.json); what was decided is also kept in review.json next to the
proposal, so that a review can be stopped and picked up again, and a later find doesn't ask again about the
same proposal."""
import io, json, os, sys, threading, webbrowser
from http.server import HTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, unquote
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, 'pics')]
import render, lettering
from pictures import fixed
from sheets import show

def fingerprint(lines): return json.dumps(lines, sort_keys=True)

def reviewed(path):
    """review.json: {key: {"found": the proposal decided on, "choice": ...}}"""
    try:
        with open(path) as f: return json.load(f)
    except FileNotFoundError: return {}

class Review:
    def __init__(self, cat, found_path, list_path):
        self.found = lettering.load(found_path); self.list_path = list_path
        self.state_path = os.path.join(os.path.dirname(os.path.abspath(found_path)), 'review.json')
        self.state = reviewed(self.state_path)
        self.byk = {lettering.key(r): r for r in reversed(cat)}
        self.keys = sorted((k for k in self.found if k in self.byk), key=lettering.order)
        self.typed = {}                 # key -> lines fitted from typed text, not yet taken
        self.lock = threading.Lock()

    def current(self): return lettering.load(self.list_path)

    def items(self):
        L = self.current(); out = []
        for k in self.keys:
            st = self.state.get(k)
            done = st['choice'] if st and st['found'] == fingerprint(self.found[k]) else None
            r = self.byk[k]
            out.append(dict(key=k, w=r['w'], h=r['h'], done=done,
                            list=' / '.join(l['text'] or '?' for l in L[k]) if L.get(k) else None,
                            in_list=k in L,
                            found=' / '.join(l['text'] or '?' for l in self.found[k]),
                            typed=' / '.join(l['text'] for l in self.typed[k]) if k in self.typed else None))
        return out

    def image(self, k, which):
        r = self.byk[k]; L = self.current()
        lines = {'sony': None, 'list': L.get(k) or None, 'found': self.found[k], 'typed': self.typed.get(k)}[which]
        p = r['pic']
        if lines:
            render.LEVELS = 8
            p = fixed(p, lettering.by_hash({k: lines}, [r])[r['h_']])
        sc = max(2, min(8, 160 // max(1, r['h']), 520 // max(1, r['w'])))
        b = io.BytesIO(); show(p, sc).save(b, 'PNG'); return b.getvalue()

    def fit(self, k, text):
        L = self.current()
        base = self.found[k] if len(self.found[k]) == len(text.split(' / ')) or not L.get(k) else L[k]
        lines, why = lettering.fit(text, base)
        if lines is None and L.get(k) and base is not L[k]: lines, why = lettering.fit(text, L[k])
        if lines is None: return dict(error=why)
        self.typed[k] = lines
        return dict(note=why)

    def decide(self, k, choice):
        with self.lock:
            L = self.current()
            if choice == 'found': L[k] = self.found[k]
            elif choice == 'none': L[k] = []
            elif choice == 'typed':
                if k not in self.typed: return 'nothing typed yet'
                L[k] = self.typed.pop(k)
            elif choice != 'list': return 'what is ' + choice
            if choice != 'list': lettering.save(L, self.list_path)
            self.state[k] = dict(found=fingerprint(self.found[k]), choice=choice)
            with open(self.state_path, 'w') as f: json.dump(self.state, f, indent=0)

def serve(rv, port=8765):
    class H(BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def send(self, code, body, typ):
            if isinstance(body, str): body = body.encode()
            self.send_response(code); self.send_header('Content-Type', typ)
            self.send_header('Content-Length', str(len(body))); self.send_header('Cache-Control', 'no-store')
            self.end_headers(); self.wfile.write(body)
        def do_GET(self):
            u = urlparse(self.path); parts = [unquote(x) for x in u.path.split('/')[1:]]
            if u.path == '/': return self.send(200, PAGE, 'text/html; charset=utf-8')
            if u.path == '/items': return self.send(200, json.dumps(rv.items()), 'application/json')
            if len(parts) == 3 and parts[0] == 'img' and parts[1] in rv.byk and parts[2] in ('sony', 'list', 'found', 'typed'):
                return self.send(200, rv.image(parts[1], parts[2]), 'image/png')
            self.send(404, 'no', 'text/plain')
        def do_POST(self):
            n = int(self.headers.get('Content-Length', 0)); d = json.loads(self.rfile.read(n) or b'{}')
            k = d.get('key')
            if k not in rv.found: return self.send(400, json.dumps(dict(error='no such picture')), 'application/json')
            res = rv.fit(k, d.get('text', '')) if self.path == '/fit' else dict(error=rv.decide(k, d.get('choice')))
            self.send(200, json.dumps(res), 'application/json')
    httpd = HTTPServer(('127.0.0.1', port), H)
    url = 'http://127.0.0.1:%d/' % port
    print('review: %s  (%d pictures; Ctrl+C here when done)' % (url, len(rv.keys)))
    try: webbrowser.open(url)
    except Exception: pass
    try: httpd.serve_forever()
    except KeyboardInterrupt: print()

PAGE = r'''<!doctype html><html><head><meta charset="utf-8"><title>Lettering review</title>
<style>
:root { --bg: #1b1b1b; --fg: #e6e6e6; --dim: #8a8a8a; --card: #262626; --pick: #4caf50; --line: #3a3a3a; }
body { margin: 0; background: var(--bg); color: var(--fg); font: 15px/1.4 system-ui, sans-serif; }
header { display: flex; gap: 16px; align-items: baseline; padding: 10px 16px; border-bottom: 1px solid var(--line); }
header b { font-size: 17px; } #pos { color: var(--dim); } #bar { flex: 1; height: 6px; background: var(--line); }
#bar div { height: 6px; background: var(--pick); }
main { padding: 16px; } .row { display: flex; gap: 16px; flex-wrap: wrap; }
.v { background: var(--card); border: 2px solid transparent; border-radius: 6px; padding: 8px; }
.v.picked { border-color: var(--pick); } .v h3 { margin: 0 0 6px; font-size: 14px; font-weight: 600; }
.v h3 kbd { margin-right: 6px; } .v .t { color: var(--dim); margin-top: 6px; min-height: 1.4em; }
img { image-rendering: pixelated; display: block; }
kbd { background: #3a3a3a; border-radius: 3px; padding: 0 5px; font: 13px monospace; }
#typing { margin-top: 16px; display: none; } #typing input { font: 16px monospace; width: 420px; padding: 4px; }
#err { color: #ff8a80; margin-top: 8px; min-height: 1.4em; } #err.note { color: #ffd180; }
#keys { color: var(--dim); margin-top: 16px; } #keys kbd { color: var(--fg); }
.none { color: var(--dim); font-style: italic; height: 60px; display: flex; align-items: center; }
</style></head><body>
<header><b id="key"></b><span id="pos"></span><div id="bar"><div></div></div><span id="left"></span></header>
<main>
<div class="row" id="row"></div>
<div id="typing"><input id="text" placeholder="what it says (lines separated by ' / ')"> <kbd>Enter</kbd> fit &nbsp; <kbd>Esc</kbd> back</div>
<div id="err"></div>
<div id="keys"><kbd>1</kbd> keep the list's &nbsp; <kbd>2</kbd> take what was found &nbsp; <kbd>0</kbd> leave Sony's lettering
&nbsp; <kbd>t</kbd> type what it says, then <kbd>3</kbd> take that &nbsp; <kbd>&larr;</kbd> <kbd>&rarr;</kbd> previous / next
&nbsp; <kbd>n</kbd> next undecided</div>
</main>
<script>
let items = [], i = 0, stamp = 0;
const $ = id => document.getElementById(id);
async function load() { items = await (await fetch('/items')).json(); }
function card(which, title, k, text, picked) {
  const d = document.createElement('div'); d.className = 'v' + (picked ? ' picked' : '');
  d.innerHTML = '<h3>' + (k !== null ? '<kbd>' + k + '</kbd>' : '') + title + '</h3>';
  if (which) { const im = new Image(); im.src = '/img/' + encodeURIComponent(items[i].key) + '/' + which + '?' + stamp; d.appendChild(im); }
  else { const n = document.createElement('div'); n.className = 'none'; n.textContent = "nothing: Sony's stays"; d.appendChild(n); }
  const t = document.createElement('div'); t.className = 't'; t.textContent = text || ''; d.appendChild(t);
  return d;
}
function draw() {
  const it = items[i]; if (!it) return;
  $('key').textContent = it.key; $('pos').textContent = (i + 1) + ' / ' + items.length;
  const left = items.filter(x => !x.done).length;
  $('left').textContent = left ? left + ' undecided' : 'all decided';
  $('bar').firstChild.style.width = (100 * (items.length - left) / items.length) + '%';
  const r = $('row'); r.innerHTML = '';
  r.appendChild(card('sony', "Sony's", null, '', it.done === 'none'));
  r.appendChild(card(it.list ? 'list' : null, 'the list' + (it.done === 'typed' ? ' (as typed)' : it.in_list ? '' : ' (not in it)'), 1, it.list,
                     it.done === 'list' || it.done === 'typed'));
  r.appendChild(card('found', 'found', 2, it.found, it.done === 'found'));
  if (it.typed) r.appendChild(card('typed', 'typed', 3, it.typed, false));
}
async function decide(choice) {
  const it = items[i];
  const res = await (await fetch('/decide', {method: 'POST', body: JSON.stringify({key: it.key, choice})})).json();
  if (res.error) { $('err').textContent = res.error; return; }
  $('err').textContent = ''; stamp++; await load(); next(true);
}
function next(undecided) {
  $('err').textContent = '';
  if (undecided) { for (let k = 1; k <= items.length; k++) { const j = (i + k) % items.length; if (!items[j].done) { i = j; break; } } }
  else i = Math.min(items.length - 1, i + 1);
  draw();
}
async function fit() {
  const res = await (await fetch('/fit', {method: 'POST', body: JSON.stringify({key: items[i].key, text: $('text').value})})).json();
  $('err').textContent = res.error || res.note || ''; $('err').className = res.error ? '' : 'note'; if (res.error) return;
  $('typing').style.display = 'none'; $('text').blur(); stamp++; await load(); draw();
}
document.addEventListener('keydown', e => {
  if (document.activeElement === $('text')) {
    if (e.key === 'Enter') fit();
    if (e.key === 'Escape') { $('typing').style.display = 'none'; $('text').blur(); }
    return;
  }
  const k = e.key;
  if (k === '1') decide('list'); else if (k === '2') decide('found'); else if (k === '0') decide('none');
  else if (k === '3' && items[i].typed) decide('typed');
  else if (k === 't') { e.preventDefault(); $('typing').style.display = 'block'; $('text').value = items[i].typed || items[i].found; $('text').focus(); $('text').select(); }
  else if (k === 'ArrowRight') next(false); else if (k === 'ArrowLeft') { $('err').textContent = ''; i = Math.max(0, i - 1); draw(); }
  else if (k === 'n') next(true);
});
load().then(() => { i = Math.max(0, items.findIndex(x => !x.done)); draw(); });
</script></body></html>'''
