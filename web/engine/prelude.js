// web/engine/prelude.js -- browser API surface for Weave, layered on the C
// primitives in js.c (Node.prototype methods + the __weave host object).
// Regenerate js_prelude.h after editing: web/host/gen_prelude.sh
(function () {
'use strict';
const W = __weave, P = W.NodeProto, doc = W.document, g = globalThis;
g.window = g; g.self = g; g.top = g; g.parent = g; g.frames = g; g.document = doc;

const NODE = { ELEMENT_NODE: 1, TEXT_NODE: 3, COMMENT_NODE: 8, DOCUMENT_NODE: 9, DOCUMENT_FRAGMENT_NODE: 11 };
Object.assign(P, NODE);
// One prototype serves every node, so "instanceof" is answered from the node
// itself (its type and tag). A subclass, which only custom elements make, is
// answered the ordinary way, by prototype.
const hasInst = (C, test) => Object.defineProperty(C, Symbol.hasInstance, { value(x) {
  if (this !== C) return Function.prototype[Symbol.hasInstance].call(this, x);
  return x != null && typeof x === 'object' && typeof x.nodeType === 'number' && test(x);
} });
const ctor = (name, test, make) => {
  const C = function () { if (make) return make.apply(null, arguments); throw new TypeError('Illegal constructor'); };
  Object.defineProperty(C, 'name', { value: name });
  C.prototype = P; hasInst(C, test); g[name] = C;
  return C;
};
const isEl = x => x.nodeType === 1;
Object.assign(ctor('Node', () => true), NODE);
ctor('Element', isEl);
ctor('Text', x => x.nodeType === 3, s => doc.createTextNode(s === undefined ? '' : String(s)));
ctor('Comment', x => x.nodeType === 8, s => doc.createComment(s === undefined ? '' : String(s)));
ctor('CharacterData', x => x.nodeType === 3 || x.nodeType === 8);
ctor('Document', x => x.nodeType === 9); ctor('HTMLDocument', x => x.nodeType === 9);
ctor('DocumentFragment', x => x.nodeType === 11, () => doc.createDocumentFragment());
ctor('ShadowRoot', () => false); ctor('CDATASection', () => false); ctor('ProcessingInstruction', () => false); ctor('DocumentType', x => x.nodeType === 10);
ctor('SVGElement', x => isEl(x) && (x.localName === 'svg' || x.closest('svg') !== null));
for (const [n, tag] of Object.entries({ HTMLDivElement: 'div', HTMLAnchorElement: 'a', HTMLInputElement: 'input',
  HTMLButtonElement: 'button', HTMLFormElement: 'form', HTMLImageElement: 'img', HTMLScriptElement: 'script',
  HTMLSelectElement: 'select', HTMLTextAreaElement: 'textarea', HTMLIFrameElement: 'iframe', HTMLCanvasElement: 'canvas',
  HTMLVideoElement: 'video', HTMLAudioElement: 'audio', HTMLTemplateElement: 'template', HTMLBodyElement: 'body',
  HTMLSpanElement: 'span', HTMLUListElement: 'ul', HTMLLIElement: 'li', HTMLTableElement: 'table', HTMLLinkElement: 'link',
  HTMLStyleElement: 'style', HTMLMetaElement: 'meta', HTMLParagraphElement: 'p', HTMLLabelElement: 'label',
  HTMLOptionElement: 'option', HTMLDetailsElement: 'details', HTMLDialogElement: 'dialog', HTMLHtmlElement: 'html',
  HTMLHeadElement: 'head', HTMLSlotElement: 'slot', HTMLPreElement: 'pre', HTMLOListElement: 'ol' }))
  ctor(n, x => isEl(x) && x.localName === tag);
ctor('HTMLHeadingElement', x => isEl(x) && /^h[1-6]$/.test(x.localName));
ctor('HTMLMediaElement', x => isEl(x) && (x.localName === 'video' || x.localName === 'audio'));
// HTMLElement can be extended: "class X extends HTMLElement" is a custom
// element. super() hands back the element being upgraded (or a new one).
const upgrading = [], ceDefs = new Map(), ceNames = new Map(), ceWaiters = new Map();
let ceAny = false, ceSel = '';
const rawCreate = P.createElement;
function HTMLElement() {
  const nt = new.target;
  if (!nt || nt === HTMLElement) throw new TypeError('Illegal constructor');
  let el = upgrading.length ? upgrading[upgrading.length - 1] : null;
  if (el) upgrading[upgrading.length - 1] = null;
  else {
    const name = ceNames.get(nt);
    if (!name) throw new TypeError('Illegal constructor');
    el = rawCreate.call(doc, name); el.__ce = 1;
  }
  Object.setPrototypeOf(el, nt.prototype);
  return el;
}
HTMLElement.prototype = P; hasInst(HTMLElement, isEl); g.HTMLElement = HTMLElement;
g.EventTarget = function EventTarget() {};

const def = (o, name, get, set) => Object.defineProperty(o, name, { get, set, configurable: true });
const attrProp = (prop, attr) => def(P, prop, function () { return this.nodeType === 1 ? (this.getAttribute(attr) || '') : ''; },
  function (v) { this.setAttribute(attr, String(v)); });
const boolProp = (prop, attr) => def(P, prop, function () { return this.nodeType === 1 && this.hasAttribute(attr); },
  function (v) { v ? this.setAttribute(attr, '') : this.removeAttribute(attr); });

def(P, 'childNodes', function () { return this._childNodes(); });
def(P, 'children', function () { return this._children(); });
def(P, 'childElementCount', function () { return this._children().length; });
attrProp('id', 'id'); attrProp('className', 'class'); attrProp('name', 'name'); attrProp('type', 'type');
attrProp('alt', 'alt'); attrProp('rel', 'rel'); attrProp('lang', 'lang'); attrProp('dir', 'dir');
attrProp('placeholder', 'placeholder'); attrProp('target', 'target'); attrProp('role', 'role');
attrProp('method', 'method'); attrProp('htmlFor', 'for'); attrProp('width', 'width'); attrProp('height', 'height');
for (const a of ['hidden', 'disabled', 'checked', 'selected', 'required', 'multiple', 'autofocus', 'defer', 'async', 'open'])
  boolProp(a, a);
boolProp('readOnly', 'readonly');
for (const a of ['href', 'src', 'action']) def(P, a, function () {
  const v = this.nodeType === 1 ? this.getAttribute(a) : null;
  if (v == null) return '';
  try { return new URL(v, W.url).href; } catch (e) { return v; }
}, function (v) { this.setAttribute(a, String(v)); });
def(P, 'value', function () {
  if (this.localName === 'textarea' && !this.hasAttribute('value')) return this.textContent;
  if (this.localName === 'select') {
    const o = this.querySelector('option[selected]') || this.querySelector('option');
    return o ? (o.getAttribute('value') ?? o.textContent) : '';
  }
  return this.nodeType === 1 ? (this.getAttribute('value') ?? '') : '';
}, function (v) {
  if (this.localName === 'select') {
    let found = false;
    for (const o of this.querySelectorAll('option')) {
      const match = !found && (o.getAttribute('value') ?? o.textContent) === String(v);
      o.selected = match; found ||= match;
    }
  } else this.setAttribute('value', String(v));
});
def(P, 'tabIndex', () => 0, () => {});
// <a> and <area>: the parts of their address (HTMLHyperlinkElementUtils)
for (const k of ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'origin', 'username', 'password'])
  def(P, k, function () {
    if (this.nodeType !== 1 || (this.localName !== 'a' && this.localName !== 'area')) return undefined;
    const h = this.getAttribute('href');
    if (h == null) return '';
    try { return new URL(h, W.url)[k]; } catch (e) { return ''; }
  }, function (v) {
    if (this.nodeType !== 1 || (this.localName !== 'a' && this.localName !== 'area')) {   // anything else: an ordinary property (ShadyDOM keeps a root's host here)
      Object.defineProperty(this, k, { value: v, writable: true, configurable: true, enumerable: true }); return;
    }
    if (k === 'origin') return;
    try { const u = new URL(this.getAttribute('href') || W.url, W.url); if (k === 'host') { const [hn, p] = String(v).split(':'); u.hostname = hn; u.port = p || ''; } else u[k] = String(v); this.setAttribute('href', u.href); } catch (e) {}
  });
def(P, 'classList', function () { return new DOMTokenList(this); });
const camelToData = k => 'data-' + k.replace(/[A-Z]/g, m => '-' + m.toLowerCase());
def(P, 'dataset', function () {
  const el = this;
  return new Proxy({}, {
    get(_, k) { return typeof k === 'string' ? (el.getAttribute(camelToData(k)) ?? undefined) : undefined; },
    set(_, k, v) { el.setAttribute(camelToData(k), String(v)); return true; },
    deleteProperty(_, k) { el.removeAttribute(camelToData(k)); return true; },
    has(_, k) { return el.hasAttribute(camelToData(k)); },
  });
});
def(P, 'style', function () { return styleProxy(this); }, function (v) { this.setAttribute('style', String(v)); });
const rect = el => el.nodeType === 1 ? el.getBoundingClientRect() : { width: 0, height: 0, top: 0, left: 0 };
def(P, 'offsetWidth', function () { return rect(this).width | 0; });
def(P, 'offsetHeight', function () { return rect(this).height | 0; });
def(P, 'clientWidth', function () { return rect(this).width | 0; });
def(P, 'clientHeight', function () { return rect(this).height | 0; });
def(P, 'offsetTop', function () { return (rect(this).top + g.scrollY) | 0; });
def(P, 'offsetLeft', function () { return rect(this).left | 0; });
def(P, 'offsetParent', function () { return this.parentElement; });
def(P, 'scrollHeight', function () { return rect(this).height | 0; });
def(P, 'scrollWidth', function () { return rect(this).width | 0; });
def(P, 'scrollTop', () => 0, () => {}); def(P, 'scrollLeft', () => 0, () => {});
def(P, 'cookie', () => W.cookieGet(), v => { W.cookieSet(String(v)); });
def(P, 'defaultView', () => g);
def(P, 'activeElement', () => doc.body);
def(P, 'forms', function () { return this.querySelectorAll('form'); });
def(P, 'images', function () { return this.querySelectorAll('img'); });
def(P, 'links', function () { return this.querySelectorAll('a[href]'); });
def(P, 'scripts', function () { return this.querySelectorAll('script'); });
def(P, 'URL', () => curUrl);
def(P, 'documentURI', () => curUrl);
def(P, 'referrer', () => '');
def(P, 'visibilityState', () => 'visible');
def(P, 'currentScript', () => W.currentScript());
def(P, 'characterSet', () => 'UTF-8');
def(P, 'compatMode', () => 'CSS1Compat');
def(P, 'options', function () { return this.querySelectorAll('option'); });
def(P, 'selectedIndex', function () {
  const o = this.querySelectorAll('option');
  for (let i = 0; i < o.length; i++) if (o[i].hasAttribute('selected')) return i;
  return o.length ? 0 : -1;
}, function (i) { this.querySelectorAll('option').forEach((x, k) => k === i ? x.setAttribute('selected', '') : x.removeAttribute('selected')); });
def(P, 'content', function () {
  if (this.localName === 'meta') return this.getAttribute('content') || '';
  const t = this._tcontent();          // a <template>'s own fragment
  if (t) {
    // markup put in with innerHTML / appendChild landed on the element itself: it belongs in content
    for (const c of [...this._childNodes()]) N.appendChild.call(t, c);
    return t;
  }
  const f = doc.createDocumentFragment();
  for (const c of this.childNodes) f.appendChild(c.cloneNode(true));
  return f;
}, function (v) { this.setAttribute('content', String(v)); });
def(P, 'shadowRoot', function () { const r = this.__shadow; return r && r.mode === 'open' ? r : null; });
def(P, 'namespaceURI', () => 'http://www.w3.org/1999/xhtml');

const qsa = P.querySelectorAll;
P.querySelectorAll = function (s) { const r = qsa.call(this, s); r.item = i => r[i] ?? null; return r; };
P.getElementsByTagName = function (t) { return this.querySelectorAll(t); };
P.getElementsByClassName = function (c) {
  const sel = String(c).trim().split(/\s+/).filter(Boolean).map(x => '.' + g.CSS.escape(x)).join('');
  return sel ? this.querySelectorAll(sel) : [];
};
P.getElementsByName = function (n) { return this.querySelectorAll('[name="' + String(n).replace(/[\\"]/g, '\\$&') + '"]'); };
const toNode = x => typeof x === 'string' ? doc.createTextNode(x) : x;
P.append = function (...ns) { for (const x of ns) this.appendChild(toNode(x)); };
P.prepend = function (...ns) { const f = this.firstChild; for (const x of ns) this.insertBefore(toNode(x), f); };
P.before = function (...ns) { const p = this.parentNode; if (p) for (const x of ns) p.insertBefore(toNode(x), this); };
P.after = function (...ns) { const p = this.parentNode; if (!p) return; const nx = this.nextSibling; for (const x of ns) p.insertBefore(toNode(x), nx); };
P.replaceWith = function (...ns) { if (this.parentNode) { this.before(...ns); this.remove(); } };
P.replaceChildren = function (...ns) { while (this.firstChild) this.removeChild(this.firstChild); this.append(...ns); };
P.toggleAttribute = function (a, f) { const on = f === undefined ? !this.hasAttribute(a) : !!f; on ? this.setAttribute(a, '') : this.removeAttribute(a); return on; };
P.focus = P.blur = P.scrollIntoView = P.select = P.normalize = P.reset = function () {};
P.submit = P.requestSubmit = function () { const b = this.querySelector('[type=submit],button'); if (b) b.click(); };
P.showModal = P.show = function () { this.setAttribute('open', ''); };
P.close = function () { this.removeAttribute('open'); };
P.getClientRects = function () { return [this.getBoundingClientRect()]; };
// Shadow trees are kept apart and not drawn: the element's own children stay
// on screen (what a component renders into its shadow is lost, what the page
// author wrote inside it is not).
// Pages that bring the ShadyDOM polyfill (YouTube's Polymer app) are told to use it:
// it renders components into the ordinary tree, which is drawn; native shadow trees are not.
if (!g.ShadyDOM) g.ShadyDOM = { force: true };
P.attachShadow = function (o) {
  const r = rawCreate.call(doc, 'weave-shadow');
  r.host = this; r.mode = (o && o.mode) || 'open';
  this.__shadow = r;
  return r;
};
P.animate = function () { return { finished: Promise.resolve(), cancel() {}, play() {}, pause() {}, finish() {} }; };
P.isEqualNode = P.isSameNode = function (o) { return o === this; };
P.compareDocumentPosition = function (o) { return this.contains(o) ? 20 : (o && o.contains && o.contains(this)) ? 10 : 4; };
P.createEvent = function (kind) {
  const k = String(kind || '');
  return /^customevents?$/i.test(k) ? new CustomEvent('') : /^mouseevents?$/i.test(k) ? new g.MouseEvent('') : /^keyboardevents?$/i.test(k) ? new g.KeyboardEvent('') : new Event('');
};
P.createElementNS = function (ns, n) { return doc.createElement(n); };
P.importNode = function (n, deep) { return n.cloneNode(deep); };
P.adoptNode = function (n) { return n; };
P.hasFocus = function () { return true; };
P.execCommand = function () { return false; };
P.setAttributeNS = function (ns, n, v) { this.setAttribute(n, v); };
P.getAttributeNS = function (ns, n) { return this.getAttribute(n); };
P.removeAttributeNS = function (ns, n) { this.removeAttribute(n); };
P.setPointerCapture = P.releasePointerCapture = function () {};

// ---- what happens when the tree changes ----
// Three things watch the tree: MutationObserver, custom elements (connected /
// disconnected / attributeChanged) and <script> elements a script adds, which
// have to be fetched and run. The native methods are wrapped once; when nobody
// is watching ("hot" is false) the wrappers cost one test.
const N = { appendChild: P.appendChild, insertBefore: P.insertBefore, removeChild: P.removeChild, replaceChild: P.replaceChild,
  remove: P.remove, setAttribute: P.setAttribute, removeAttribute: P.removeAttribute, insertAdjacentHTML: P.insertAdjacentHTML,
  cloneNode: P.cloneNode };
const dInner = Object.getOwnPropertyDescriptor(P, 'innerHTML'), dText = Object.getOwnPropertyDescriptor(P, 'textContent'),
  dData = Object.getOwnPropertyDescriptor(P, 'data');
let observers = [], dynPending = 0;
const hot = () => ceAny || dynPending > 0 || observers.length > 0;
const guard = (fn, self, ...a) => { try { return fn.apply(self, a); } catch (e) { report(e); } };

function notify(type, target, extra) {
  for (const r of observers) {
    const o = r.opts;
    if (type === 'childList' ? !o.childList : type === 'attributes' ? !o.attributes : !o.characterData) continue;
    if (r.target !== target && !(o.subtree && r.target.contains(target))) continue;
    if (type === 'attributes' && o.attributeFilter && !o.attributeFilter.includes(extra.attributeName)) continue;
    r.mo._queue(Object.assign({ type, target, addedNodes: [], removedNodes: [], previousSibling: null, nextSibling: null,
      attributeName: null, attributeNamespace: null, oldValue: null }, extra));
  }
}
g.MutationObserver = class MutationObserver {
  constructor(cb) { this._cb = cb; this._recs = []; this._sched = false; }
  observe(target, opts) {
    opts = Object.assign({}, opts);
    if (opts.attributeFilter || opts.attributeOldValue) opts.attributes = opts.attributes !== false;
    if (opts.characterDataOldValue) opts.characterData = opts.characterData !== false;
    observers = observers.filter(r => !(r.mo === this && r.target === target));
    if (target) observers.push({ mo: this, target, opts });
  }
  disconnect() { observers = observers.filter(r => r.mo !== this); this._recs = []; }
  takeRecords() { const r = this._recs; this._recs = []; return r; }
  _queue(rec) {
    this._recs.push(rec);
    if (this._sched) return;
    this._sched = true;
    Promise.resolve().then(() => { this._sched = false; const r = this.takeRecords(); if (r.length) guard(this._cb, this, r, this); });
  }
};

function ceUpgrade(el) {
  const d = ceDefs.get(el.localName);
  if (!d || el.__ce) return;
  el.__ce = 1;
  upgrading.push(el);
  try { new d.cls(); } catch (e) { report(e); } finally { upgrading.pop(); }
  if (Object.getPrototypeOf(el) !== d.cls.prototype) Object.setPrototypeOf(el, d.cls.prototype);
  if (el.attributeChangedCallback) for (const a of d.observed) if (el.hasAttribute(a)) guard(el.attributeChangedCallback, el, a, null, el.getAttribute(a), null);
  if (el.isConnected && el.connectedCallback) guard(el.connectedCallback, el);
}
const ceConnect = el => { if (!el.__ce) ceUpgrade(el); else if (el.connectedCallback && ceDefs.has(el.localName)) guard(el.connectedCallback, el); };
const ceEach = (root, fn) => { if (!ceAny || root.nodeType !== 1) return; if (ceDefs.has(root.localName)) fn(root); if (root.firstChild) for (const c of root.querySelectorAll(ceSel)) fn(c); };
g.customElements = {
  define(name, cls) {
    name = String(name).toLowerCase();
    if (ceDefs.has(name) || typeof cls !== 'function') return;
    let observed = [];
    try { observed = [...(cls.observedAttributes || [])].map(String); } catch (e) {}
    ceDefs.set(name, { cls, observed }); ceNames.set(cls, name); ceAny = true;
    ceSel = [...ceDefs.keys()].map(k => k.replace(/([^\w-])/g, '\\$1')).join(',');
    for (const el of doc.querySelectorAll(name.replace(/([^\w-])/g, '\\$1'))) ceUpgrade(el);
    const w = ceWaiters.get(name);
    if (w) { ceWaiters.delete(name); for (const f of w) f(cls); }
  },
  get(name) { const d = ceDefs.get(String(name).toLowerCase()); return d ? d.cls : undefined; },
  getName(cls) { return ceNames.get(cls) ?? null; },
  whenDefined(name) {
    name = String(name).toLowerCase();
    const d = ceDefs.get(name);
    if (d) return Promise.resolve(d.cls);
    return new Promise(r => { if (!ceWaiters.has(name)) ceWaiters.set(name, []); ceWaiters.get(name).push(r); });
  },
  upgrade(root) { if (root) ceEach(root, ceUpgrade); },
};

// A <script> made with createElement runs when it joins the document: inline
// text at once, a file a moment later (then its load or error event fires).
function queueScript(el) {
  if (el.__ran || !el.__dyn) return;
  el.__ran = true; dynPending--;
  const type = (el.getAttribute('type') || '').trim().toLowerCase(), isMod = type === 'module';
  if (type && !isMod && !/^(text|application)\/(x-)?(java|ecma)script$/.test(type)) return;
  const src = el.getAttribute('src');
  if (!src) { const t = el.textContent; if (t) W.runScript('', isMod, el, t); return; }
  g.setTimeout(() => { const ok = W.runScript(src, isMod, el); el.dispatchEvent(new Event(ok ? 'load' : 'error')); }, 0);
}
function connected(n) {
  if (n.nodeType !== 1) return;
  if (dynPending > 0) { if (n.localName === 'script') queueScript(n); else if (n.firstChild) for (const s of n.querySelectorAll('script')) queueScript(s); }
  ceEach(n, ceConnect);
}
function inserted(parent, node, kids) {
  const nodes = kids || [node];
  if (observers.length) notify('childList', parent, { addedNodes: nodes });
  if (parent.isConnected) for (const n of nodes) connected(n);
}
function removed(parent, node) {
  if (observers.length) notify('childList', parent, { removedNodes: [node] });
  if (parent.isConnected) ceEach(node, el => { if (el.__ce && el.disconnectedCallback) guard(el.disconnectedCallback, el); });
}
const fragKids = n => n && n.nodeType === 11 ? [...n.childNodes] : null;
P.appendChild = function (c) {
  if (!hot()) return N.appendChild.call(this, c);
  const k = fragKids(c), op = c && c.parentNode, r = N.appendChild.call(this, c);
  if (op) removed(op, c);
  inserted(this, c, k);
  return r;
};
P.insertBefore = function (c, ref) {
  if (!hot()) return N.insertBefore.call(this, c, ref);
  const k = fragKids(c), op = c && c.parentNode, r = N.insertBefore.call(this, c, ref);
  if (op) removed(op, c);
  inserted(this, c, k);
  return r;
};
P.removeChild = function (c) { const r = N.removeChild.call(this, c); if (hot()) removed(this, c); return r; };
P.replaceChild = function (c, old) {
  if (!hot()) return N.replaceChild.call(this, c, old);
  const k = fragKids(c), op = c && c.parentNode, r = N.replaceChild.call(this, c, old);
  if (op) removed(op, c);
  removed(this, old); inserted(this, c, k);
  return r;
};
P.remove = function () { const p = this.parentNode; N.remove.call(this); if (p && hot()) removed(p, this); };
P.setAttribute = function (a, v) {
  if (!ceAny && !observers.length) return N.setAttribute.call(this, a, v);
  a = String(a);
  const old = this.getAttribute(a);
  N.setAttribute.call(this, a, v);
  if (observers.length) notify('attributes', this, { attributeName: a, oldValue: old });
  if (this.__ce && this.attributeChangedCallback) { const d = ceDefs.get(this.localName); if (d && d.observed.includes(a)) guard(this.attributeChangedCallback, this, a, old, String(v), null); }
};
P.removeAttribute = function (a) {
  if (!ceAny && !observers.length) return N.removeAttribute.call(this, a);
  a = String(a);
  const old = this.getAttribute(a);
  N.removeAttribute.call(this, a);
  if (old === null) return;
  if (observers.length) notify('attributes', this, { attributeName: a, oldValue: old });
  if (this.__ce && this.attributeChangedCallback) { const d = ceDefs.get(this.localName); if (d && d.observed.includes(a)) guard(this.attributeChangedCallback, this, a, old, null, null); }
};
// Markup put in by innerHTML: its scripts do not run (as in every browser),
// its custom elements do come alive.
const afterMarkup = (parent, old) => {
  if (observers.length) notify('childList', parent, { addedNodes: [...parent.childNodes].filter(n => !old.includes(n)), removedNodes: old.filter(n => n.parentNode !== parent) });
  if (ceAny && parent.nodeType === 1 && parent.firstChild) for (const c of parent.querySelectorAll(ceSel)) parent.isConnected ? (c.__ce || ceUpgrade(c)) : ceUpgrade(c);
};
Object.defineProperty(P, 'innerHTML', { get: dInner.get, configurable: true, set(v) {
  if (!hot()) return dInner.set.call(this, v);
  const old = [...this.childNodes];
  if (this.isConnected) for (const o of old) ceEach(o, el => { if (el.__ce && el.disconnectedCallback) guard(el.disconnectedCallback, el); });
  dInner.set.call(this, v);
  afterMarkup(this, old);
} });
for (const name of ['textContent', 'innerText']) Object.defineProperty(P, name, { get: dText.get, configurable: true, set(v) {
  if (!observers.length) return dText.set.call(this, v);
  const old = [...this.childNodes];
  dText.set.call(this, v);
  if (this.nodeType === 3 || this.nodeType === 8) notify('characterData', this, {});
  else notify('childList', this, { addedNodes: [...this.childNodes], removedNodes: old });
} });
for (const name of ['data', 'nodeValue']) Object.defineProperty(P, name, { get: dData.get, configurable: true, set(v) {
  dData.set.call(this, v);
  if (observers.length) notify('characterData', this, {});
} });
P.insertAdjacentHTML = function (pos, html) {
  if (!hot()) return N.insertAdjacentHTML.call(this, pos, html);
  const p = /^(beforebegin|afterend)$/i.test(String(pos)) ? this.parentNode : this;
  const old = p ? [...p.childNodes] : [];
  N.insertAdjacentHTML.call(this, pos, html);
  if (p) afterMarkup(p, old);
};
P.cloneNode = function (deep) { const c = N.cloneNode.call(this, deep); if (ceAny) ceEach(c, ceUpgrade); return c; };
P.createElement = function (name, opts) {
  const el = rawCreate.call(this, name);
  if (!el) return el;
  if (ceAny && ceDefs.has(el.localName)) ceUpgrade(el);
  else if (el.localName === 'script') { el.__dyn = true; dynPending++; }
  return el;
};

// ---- walking and ranges (templating libraries use these) ----
g.NodeFilter = { SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1, SHOW_TEXT: 4, SHOW_COMMENT: 128, FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3 };
P.createTreeWalker = P.createNodeIterator = function (root, show, filter) {
  show = show == null ? 0xFFFFFFFF : show >>> 0;
  const verdict = n => {
    if (!((show >>> (n.nodeType - 1)) & 1)) return 3;
    if (!filter) return 1;
    return typeof filter === 'function' ? filter(n) : filter.acceptNode(n);
  };
  const step = (n, skipKids) => {
    if (!skipKids && n.firstChild) return n.firstChild;
    while (n && n !== root) { if (n.nextSibling) return n.nextSibling; n = n.parentNode; }
    return null;
  };
  return { root, whatToShow: show, filter: filter || null, currentNode: root, referenceNode: root,
    nextNode() {
      let n = this.currentNode, skip = false;
      while ((n = step(n, skip))) { const v = verdict(n); if (v === 1) return (this.currentNode = this.referenceNode = n); skip = v === 2; }
      return null;
    },
    previousNode() { return null; },
    parentNode() { let n = this.currentNode; while (n && n !== root) { n = n.parentNode; if (n && verdict(n) === 1) return (this.currentNode = n); } return null; },
    firstChild() { for (let n = this.currentNode.firstChild; n; n = n.nextSibling) if (verdict(n) === 1) return (this.currentNode = n); return null; },
    nextSibling() { for (let n = this.currentNode.nextSibling; n; n = n.nextSibling) if (verdict(n) === 1) return (this.currentNode = n); return null; },
    detach() {} };
};
P.createRange = function () {
  const zero = { x: 0, y: 0, top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0 };
  return { startContainer: doc, endContainer: doc, startOffset: 0, endOffset: 0, collapsed: true, commonAncestorContainer: doc,
    setStart() {}, setEnd() {}, setStartBefore() {}, setStartAfter() {}, setEndBefore() {}, setEndAfter() {}, selectNode() {},
    selectNodeContents() {}, collapse() {}, detach() {}, deleteContents() {}, cloneRange() { return doc.createRange(); },
    getBoundingClientRect: () => zero, getClientRects: () => [],
    createContextualFragment(html) {
      const box = doc.createElement('div'), f = doc.createDocumentFragment();
      box.innerHTML = String(html);
      while (box.firstChild) f.appendChild(box.firstChild);
      return f;
    } };
};

class DOMTokenList {
  constructor(el) { this._el = el; }
  _get() { return (this._el.getAttribute('class') || '').split(/\s+/).filter(Boolean); }
  _set(a) { this._el.setAttribute('class', a.join(' ')); }
  get length() { return this._get().length; }
  get value() { return this._el.getAttribute('class') || ''; }
  item(i) { return this._get()[i] ?? null; }
  contains(c) { return this._get().includes(c); }
  add(...cs) { const a = this._get(); let ch = false; for (const c of cs) if (!a.includes(c)) { a.push(c); ch = true; } if (ch) this._set(a); }
  remove(...cs) { const a = this._get(), b = a.filter(x => !cs.includes(x)); if (b.length !== a.length) this._set(b); }
  toggle(c, f) { const has = this.contains(c), on = f === undefined ? !has : !!f; if (on && !has) this.add(c); else if (!on && has) this.remove(c); return on; }
  replace(a, b) { if (!this.contains(a)) return false; this._set(this._get().map(x => x === a ? b : x)); return true; }
  forEach(fn, t) { this._get().forEach(fn, t); }
  [Symbol.iterator]() { return this._get()[Symbol.iterator](); }
  toString() { return this.value; }
}
g.DOMTokenList = DOMTokenList;

const kebab = k => k.startsWith('--') ? k : k.replace(/^(webkit|moz|ms)(?=[A-Z])/, '-$1').replace(/[A-Z]/g, m => '-' + m.toLowerCase());
function parseStyle(s) {
  const m = new Map();
  if (s) for (const part of s.split(';')) {
    const i = part.indexOf(':');
    if (i < 0) continue;
    const k = part.slice(0, i).trim().toLowerCase(), v = part.slice(i + 1).trim();
    if (k) m.set(k, v);
  }
  return m;
}
function writeStyle(el, m) { let s = ''; for (const [k, v] of m) if (v !== '') s += k + ': ' + v + '; '; el.setAttribute('style', s.trim()); }
function styleProxy(el) {
  return new Proxy({}, {
    get(_, k) {
      if (k === 'setProperty') return (n, v) => { const m = parseStyle(el.getAttribute('style')); m.set(n, v == null ? '' : String(v)); writeStyle(el, m); };
      if (k === 'getPropertyValue') return n => parseStyle(el.getAttribute('style')).get(n) || '';
      if (k === 'removeProperty') return n => { const m = parseStyle(el.getAttribute('style')), v = m.get(n) || ''; m.delete(n); writeStyle(el, m); return v; };
      if (k === 'cssText') return el.getAttribute('style') || '';
      if (typeof k !== 'string') return undefined;
      return parseStyle(el.getAttribute('style')).get(kebab(k)) || '';
    },
    set(_, k, v) {
      if (k === 'cssText') { el.setAttribute('style', String(v)); return true; }
      const m = parseStyle(el.getAttribute('style')), kk = kebab(String(k));
      if (v == null || v === '') m.delete(kk); else m.set(kk, String(v));
      writeStyle(el, m);
      return true;
    },
  });
}

// ---- events ----
class Event {
  constructor(type, o = {}) {
    this.type = String(type); this.bubbles = !!o.bubbles; this.cancelable = !!o.cancelable;
    this.composed = !!o.composed; this.defaultPrevented = false; this.target = null; this.currentTarget = null;
    this.timeStamp = W.now(); this.isTrusted = false; this._stop = false; this._stopNow = false;
  }
  preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
  stopPropagation() { this._stop = true; }
  stopImmediatePropagation() { this._stop = this._stopNow = true; }
  composedPath() { const p = []; for (let n = this.target; n; n = n.parentNode) p.push(n); p.push(g); return p; }
}
Event.prototype.initEvent = function (type, bubbles, cancelable) { this.type = String(type); this.bubbles = !!bubbles; this.cancelable = !!cancelable; };
Event.prototype.initUIEvent = Event.prototype.initMouseEvent = Event.prototype.initKeyboardEvent = function (type, bubbles, cancelable) { this.initEvent(type, bubbles, cancelable); };
Object.assign(Event, { NONE: 0, CAPTURING_PHASE: 1, AT_TARGET: 2, BUBBLING_PHASE: 3 });
Object.defineProperty(Event.prototype, 'srcElement', { get() { return this.target; } });
Object.defineProperty(Event.prototype, 'returnValue', { get() { return !this.defaultPrevented; }, set(v) { if (!v) this.preventDefault(); } });
Object.defineProperty(Event.prototype, 'cancelBubble', { get() { return this._stop; }, set(v) { if (v) this._stop = true; } });
class CustomEvent extends Event { constructor(t, o = {}) { super(t, o); this.detail = o.detail ?? null; } initCustomEvent(t, b, c, d) { this.initEvent(t, b, c); this.detail = d ?? null; } }
g.Event = Event; g.CustomEvent = CustomEvent;
for (const n of ['UIEvent', 'MouseEvent', 'KeyboardEvent', 'FocusEvent', 'InputEvent', 'PointerEvent', 'TouchEvent',
  'WheelEvent', 'SubmitEvent', 'ErrorEvent', 'PopStateEvent', 'HashChangeEvent', 'MessageEvent', 'ProgressEvent',
  'AnimationEvent', 'TransitionEvent', 'StorageEvent', 'PageTransitionEvent'])
  g[n] = class extends Event { constructor(t, o = {}) { super(t, o); Object.assign(this, o); } };

function addL(t, fn, opt) {
  if (!fn) return;
  const self = this == null ? g : this;      // a bare addEventListener(...) in a module means the window
  const l = self.__l || (self.__l = Object.create(null));   // no inherited keys: an event named "constructor" is just an event
  const list = l[t] || (l[t] = []);
  if (!list.some(x => x.fn === fn)) list.push({ fn, once: !!(opt && opt.once) });
}
function remL(t, fn) { const self = this == null ? g : this; const l = self.__l && self.__l[t]; if (!l) return; const i = l.findIndex(x => x.fn === fn); if (i >= 0) l.splice(i, 1); }
const report = e => console.error(e && e.stack ? String(e) + ' ' + e.stack : String(e));
function fire(node, ev) {
  ev.currentTarget = node;
  const ls = node.__l && node.__l[ev.type];
  if (ls) for (const x of ls.slice()) {
    try { typeof x.fn === 'function' ? x.fn.call(node, ev) : x.fn.handleEvent(ev); } catch (e) { report(e); }
    if (x.once) remL.call(node, ev.type, x.fn);
    if (ev._stopNow) return;
  }
  const h = node['on' + ev.type];
  if (typeof h === 'function') {
    try { if (h.call(node, ev) === false) ev.preventDefault(); } catch (e) { report(e); }
  } else if (node !== g && node.nodeType === 1 && node.hasAttribute('on' + ev.type)) {
    try { if (new Function('event', node.getAttribute('on' + ev.type)).call(node, ev) === false) ev.preventDefault(); } catch (e) { report(e); }
  }
}
function dispatch(ev) {
  if (!ev.target) ev.target = this;
  const path = [];
  for (let n = this; n; n = n.parentNode) path.push(n);
  path.push(g);
  fire(path[0], ev);
  if (ev.bubbles) for (let i = 1; i < path.length && !ev._stop; i++) fire(path[i], ev);
  return !ev.defaultPrevented;
}
P.addEventListener = addL; P.removeEventListener = remL; P.dispatchEvent = dispatch;
// The on<event> properties exist (null until set), as scripts test for them:
// React decides it is in an old browser when 'oninput' is not in document.
for (const n of ('click dblclick mousedown mouseup mousemove mouseover mouseout mouseenter mouseleave contextmenu wheel keydown keyup keypress ' +
  'input beforeinput change submit reset focus blur focusin focusout load error abort scroll resize select touchstart touchmove touchend ' +
  'touchcancel pointerdown pointerup pointermove pointerover pointerout pointerenter pointerleave pointercancel drag dragstart dragend ' +
  'dragover dragenter dragleave drop copy cut paste animationstart animationend animationiteration transitionend transitionstart ' +
  'transitionrun transitioncancel toggle compositionstart compositionend compositionupdate invalid readystatechange visibilitychange ' +
  'selectionchange play pause ended canplay loadeddata loadedmetadata timeupdate volumechange').split(' ')) {
  def(P, 'on' + n, function () { return (this.__h && this.__h[n]) || null; }, function (v) { (this.__h || (this.__h = {}))[n] = typeof v === 'function' ? v : null; });
  if (!(('on' + n) in g)) g['on' + n] = null;
}
g.addEventListener = addL; g.removeEventListener = remL;
{
  function EventTarget() { if (!new.target) throw new TypeError("Failed to construct 'EventTarget'"); }
  EventTarget.prototype.addEventListener = addL; EventTarget.prototype.removeEventListener = remL;
  EventTarget.prototype.dispatchEvent = function (ev) {
    if (this == null || this === g) return g.dispatchEvent(ev);
    if (typeof this.nodeType === 'number') return dispatch.call(this, ev);
    if (!ev.target) ev.target = this; fire(this, ev); return !ev.defaultPrevented;
  };
  g.EventTarget = EventTarget;
  try { Object.setPrototypeOf(P, EventTarget.prototype); } catch (e) {}
  const Win = function Window() { throw new TypeError('Illegal constructor'); };
  Win.prototype = Object.create(EventTarget.prototype, { constructor: { value: Win, writable: true, configurable: true } });
  g.Window = Win;
  try { Object.setPrototypeOf(g, Win.prototype); } catch (e) {}
}
g.dispatchEvent = function (ev) { if (!ev.target) ev.target = g; fire(g, ev); return !ev.defaultPrevented; };
P.dispatchEvent = function (ev) { return this == null ? g.dispatchEvent(ev) : dispatch.call(this, ev); };
P.click = function () { this.dispatchEvent(new g.MouseEvent('click', { bubbles: true, cancelable: true })); };
let gesture = false;
W.dispatch = function (node, type, key) {
  let ev;
  if (key !== undefined && key >= 0) {     // a key press: key is the character, or 8 / 9 / 13 / 27
    const named = { 8: 'Backspace', 9: 'Tab', 13: 'Enter', 27: 'Escape', 32: ' ' }[key];
    const ch = named || String.fromCodePoint(key), up = ch.length === 1 ? ch.toUpperCase() : '';
    const kc = named ? key : up.charCodeAt(0) < 128 ? up.charCodeAt(0) : 0;
    const code = named && key !== 32 ? named : key === 32 ? 'Space' : /[A-Z]/.test(up) ? 'Key' + up : /[0-9]/.test(up) ? 'Digit' + up : '';
    ev = new g.KeyboardEvent(type, { bubbles: true, cancelable: true, key: ch, code, keyCode: kc, which: kc, charCode: type === 'keypress' ? key : 0,
      ctrlKey: false, shiftKey: ch.length === 1 && ch !== ch.toLowerCase(), altKey: false, metaKey: false, repeat: false, location: 0, isComposing: false });
    ev.getModifierState = () => false;
  } else ev = new (type === 'click' ? g.MouseEvent : Event)(type, { bubbles: true, cancelable: true });
  ev.isTrusted = true; ev.button = 0;
  if (type === 'click' && W.debugClicks) W.log('click on <' + node.localName + ' class=' + (node.getAttribute && node.getAttribute('class')) + '>');
  gesture = type === 'click' || type === 'keydown';   // audio may start only from these
  if (gesture) activated = true;
  try { node.dispatchEvent(ev); } finally { gesture = false; }
  return ev.defaultPrevented;
};
W.fireLoad = function () {
  doc.dispatchEvent(new Event('readystatechange'));
  doc.dispatchEvent(new Event('DOMContentLoaded', { bubbles: true }));
  g.dispatchEvent(new Event('load'));
  g.dispatchEvent(new Event('pageshow'));
};

// ---- timers ----
const bind = (fn, a) => typeof fn === 'function' ? (a.length ? () => fn(...a) : fn) : () => {};
g.setTimeout = (fn, ms, ...a) => W.setTimer(bind(fn, a), ms | 0, 0);
g.setInterval = (fn, ms, ...a) => W.setTimer(bind(fn, a), ms | 0, 1);
g.clearTimeout = g.clearInterval = id => W.clearTimer(id | 0);
g.requestAnimationFrame = fn => W.setTimer(() => fn(W.now()), 16, 2);   // 2: a frame, see settle() in js.c
g.cancelAnimationFrame = id => W.clearTimer(id | 0);
g.requestIdleCallback = fn => W.setTimer(() => fn({ didTimeout: false, timeRemaining: () => 10 }), 1, 0);
g.cancelIdleCallback = id => W.clearTimer(id | 0);
g.queueMicrotask = fn => { Promise.resolve().then(fn); };

// ---- console ----
const fmt = a => a.map(x => typeof x === 'string' ? x : x instanceof Error ? x.message : (() => {
  try { return JSON.stringify(x); } catch (e) { return String(x); } })()).join(' ');
g.console = {
  log: (...a) => W.log(fmt(a)), info: (...a) => W.log(fmt(a)), warn: (...a) => W.log('warn: ' + fmt(a)),
  error: (...a) => W.log('error: ' + fmt(a)), debug() {}, trace() {}, group() {}, groupEnd() {}, groupCollapsed() {},
  table() {}, time() {}, timeEnd() {}, timeLog() {}, assert() {}, dir() {}, count() {}, countReset() {},
};

// ---- URL / location / navigator ----
class URLSearchParams {
  constructor(s = '') {
    this._p = [];
    if (typeof s === 'string') {
      s = s.replace(/^\?/, '');
      const d = x => { try { return decodeURIComponent(x.replace(/\+/g, ' ')); } catch (e) { return x; } };
      if (s) for (const kv of s.split('&')) { const i = kv.indexOf('='); this._p.push(i < 0 ? [d(kv), ''] : [d(kv.slice(0, i)), d(kv.slice(i + 1))]); }
    } else if (s && typeof s === 'object') {
      for (const e of (Symbol.iterator in s ? s : Object.entries(s))) this._p.push([String(e[0]), String(e[1])]);
    }
  }
  get size() { return this._p.length; }
  get(k) { const e = this._p.find(x => x[0] === k); return e ? e[1] : null; }
  getAll(k) { return this._p.filter(x => x[0] === k).map(x => x[1]); }
  has(k) { return this._p.some(x => x[0] === k); }
  set(k, v) { this.delete(k); this._p.push([k, String(v)]); }
  append(k, v) { this._p.push([k, String(v)]); }
  delete(k) { this._p = this._p.filter(x => x[0] !== k); }
  sort() { this._p.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0); }
  forEach(fn) { this._p.forEach(([k, v]) => fn(v, k, this)); }
  entries() { return this._p[Symbol.iterator](); }
  keys() { return this._p.map(x => x[0])[Symbol.iterator](); }
  values() { return this._p.map(x => x[1])[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  toString() { return this._p.map(([k, v]) => encodeURIComponent(k) + '=' + encodeURIComponent(v)).join('&'); }
}
g.URLSearchParams = URLSearchParams;
const URL_RE = /^([a-zA-Z][a-zA-Z0-9+.-]*:)(?:\/\/(?:([^@\/?#]*)@)?([^\/?#:]*)(?::(\d+))?)?([^?#]*)(\?[^#]*)?(#.*)?$/;
function resolveURL(base, u) {
  if (/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(u)) return u;
  const b = parseURL(base);
  if (u.startsWith('//')) return b.protocol + u;
  if (u.startsWith('/')) return b.protocol + '//' + b.host + u;
  if (u.startsWith('?')) return b.protocol + '//' + b.host + b.pathname + u;
  if (u.startsWith('#')) return b.protocol + '//' + b.host + b.pathname + b.search + u;
  const out = [];
  for (const p of (b.pathname.replace(/[^\/]*$/, '') + u).split('/')) { if (p === '..') { if (out.length > 1) out.pop(); } else if (p !== '.') out.push(p); }
  return b.protocol + '//' + b.host + out.join('/');
}
function parseURL(u, base) {
  if (base !== undefined) u = resolveURL(String(base), String(u));
  const m = URL_RE.exec(String(u));
  if (!m) throw new TypeError('Invalid URL: ' + u);
  return { protocol: m[1].toLowerCase(), username: m[2] || '', password: '', hostname: (m[3] || '').toLowerCase(),
    port: m[4] || '', get host() { return this.hostname + (this.port ? ':' + this.port : ''); },
    pathname: m[5] || (m[3] !== undefined ? '/' : ''), search: m[6] && m[6] !== '?' ? m[6] : '', hash: m[7] && m[7] !== '#' ? m[7] : '' };
}
class URL {
  constructor(u, base) { const p = parseURL(u, base); for (const k of ['protocol', 'username', 'password', 'hostname', 'port', 'pathname', 'hash']) this[k] = p[k]; this.searchParams = new URLSearchParams(p.search); }
  get host() { return this.hostname + (this.port ? ':' + this.port : ''); }
  get origin() { return this.protocol + '//' + this.host; }
  get search() { const q = this.searchParams.toString(); return q ? '?' + q : ''; }
  set search(v) { this.searchParams = new URLSearchParams(String(v)); }
  get href() { return this.protocol + '//' + this.host + this.pathname + this.search + this.hash; }
  set href(v) { const p = parseURL(v); for (const k of ['protocol', 'username', 'password', 'hostname', 'port', 'pathname', 'hash']) this[k] = p[k]; this.searchParams = new URLSearchParams(p.search); }
  toString() { return this.href; } toJSON() { return this.href; }
  static createObjectURL() { return 'blob:weave'; } static revokeObjectURL() {}
  static canParse(u, b) { try { parseURL(u, b); return true; } catch (e) { return false; } }
}
g.URL = URL; g.webkitURL = URL;
let curUrl = W.url;                    // history.pushState moves this; the document's base address stays W.url
const hashTo = v => {
  v = String(v);
  const old = curUrl, base = curUrl.replace(/#.*$/, '');
  curUrl = base + (v && v !== '#' ? (v[0] === '#' ? v : '#' + v) : '');
  if (old !== curUrl) g.setTimeout(() => g.dispatchEvent(new g.HashChangeEvent('hashchange', { oldURL: old, newURL: curUrl })), 0);
};
const loc = {
  get href() { return curUrl; }, set href(v) { W.navigate(String(v)); },
  get protocol() { return parseURL(curUrl).protocol; }, get host() { return parseURL(curUrl).host; },
  get hostname() { return parseURL(curUrl).hostname; }, get port() { return parseURL(curUrl).port; },
  get pathname() { return parseURL(curUrl).pathname; }, get search() { return parseURL(curUrl).search; },
  get hash() { return parseURL(curUrl).hash; }, set hash(v) { hashTo(v); }, get origin() { const p = parseURL(curUrl); return p.protocol + '//' + p.host; },
  assign(u) { W.navigate(String(u)); }, replace(u) { W.navigate(String(u)); }, reload() { W.navigate(curUrl); },
  toString() { return curUrl; },
};
Object.defineProperty(g, 'location', { get: () => loc, set: v => W.navigate(String(v)), configurable: true });
def(P, 'location', () => loc, v => W.navigate(String(v)));
const pushUrl = u => { if (u != null) { try { curUrl = new URL(String(u), curUrl).href; } catch (e) {} } };
g.history = { length: 1, state: null, scrollRestoration: 'auto',
  pushState(s, t, u) { this.state = s; this.length++; pushUrl(u); }, replaceState(s, t, u) { this.state = s; pushUrl(u); },
  back() {}, forward() {}, go() {} };
g.navigator = {
  userAgent: 'Mozilla/5.0 (X11; CareOS x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Weave/1.0 Chrome/124.0 Safari/537.36',
  appName: 'Netscape', appVersion: '5.0', appCodeName: 'Mozilla', product: 'Gecko', platform: 'CareOS', language: 'en-US', languages: ['en-US', 'en'],
  cookieEnabled: true, onLine: true, vendor: '', hardwareConcurrency: 1, maxTouchPoints: 0, doNotTrack: '1',
  webdriver: false, plugins: [], mimeTypes: [], sendBeacon() { return true; }, javaEnabled() { return false; },
  clipboard: { writeText() { return Promise.resolve(); }, readText() { return Promise.resolve(''); } },
  permissions: { query() { return Promise.resolve({ state: 'denied' }); } },
  storage: { estimate() { return Promise.resolve({ quota: 0, usage: 0 }); } },
};
g.screen = { width: W.width, height: W.height, availWidth: W.width, availHeight: W.height, colorDepth: 24, pixelDepth: 24, orientation: { type: 'landscape-primary', angle: 0 } };
g.innerWidth = g.outerWidth = W.width; g.innerHeight = g.outerHeight = W.height;
g.devicePixelRatio = 1; g.scrollX = g.scrollY = g.pageXOffset = g.pageYOffset = 0;
g.scrollTo = g.scroll = (x, y) => { if (x && typeof x === 'object') y = x.top; W.scrollTo(0, y | 0); };
g.scrollBy = () => {};
g.alert = m => W.log('alert: ' + m); g.confirm = () => false; g.prompt = () => null; g.print = () => {};
g.open = u => { if (u) W.navigate(String(u)); return null; };
g.close = g.focus = g.blur = g.stop = g.postMessage = () => {};
// Computed style: what layout knows (display, size, font size, colour), else the initial values.
const CS_INIT = { fontSize: '16px', fontFamily: 'sans-serif', fontWeight: '400', fontStyle: 'normal', lineHeight: 'normal', color: 'rgb(0, 0, 0)',
  backgroundColor: 'rgba(0, 0, 0, 0)', backgroundImage: 'none', display: 'block', position: 'static', visibility: 'visible', opacity: '1',
  direction: 'ltr', overflow: 'visible', overflowX: 'visible', overflowY: 'visible', transform: 'none', zIndex: 'auto', boxSizing: 'content-box',
  width: 'auto', height: 'auto', top: 'auto', left: 'auto', right: 'auto', bottom: 'auto', float: 'none', cursor: 'auto', pointerEvents: 'auto',
  textAlign: 'start', whiteSpace: 'normal', transitionDuration: '0s', transitionProperty: 'all', animationName: 'none', animationDuration: '0s',
  writingMode: 'horizontal-tb', userSelect: 'auto', content: 'normal', fill: 'rgb(0, 0, 0)', borderTopWidth: '0px', borderBottomWidth: '0px',
  borderLeftWidth: '0px', borderRightWidth: '0px' };
for (const s of ['margin', 'padding']) for (const e of ['Top', 'Right', 'Bottom', 'Left']) CS_INIT[s + e] = '0px';
const camel = n => String(n).replace(/^-(webkit|moz|ms)-/, (m, v) => v + '-').replace(/-([a-z])/g, (_, c) => c.toUpperCase());
g.getComputedStyle = el => {
  const o = el && el._computed ? el._computed() : {};
  if (el && el.nodeType === 1 && el.hasAttribute('hidden') && !o.display) o.display = 'none';
  const get = k => k in o ? o[k] : k in CS_INIT ? CS_INIT[k] : '';
  return new Proxy(o, { get(t, k) {
    if (k === 'getPropertyValue') return n => { n = String(n); if (n.startsWith('--')) { const s = el && el.style && el.style.getPropertyValue(n); return s || ''; } return get(camel(n)); };
    if (k === 'getPropertyPriority') return () => '';
    if (k === 'length') return 0;
    if (k === 'item') return () => '';
    if (k === 'cssText') return '';
    if (typeof k !== 'string') return undefined;
    return get(k);
  } });
};
g.matchMedia = q => ({ matches: W.mediaMatches(String(q)), media: String(q), onchange: null,
  addListener() {}, removeListener() {}, addEventListener() {}, removeEventListener() {} });
g.performance = { now: () => W.now(), timeOrigin: 0, timing: {}, navigation: {}, mark() {}, measure() {}, clearMarks() {},
  getEntries() { return []; }, getEntriesByName() { return []; }, getEntriesByType() { return []; } };
class Storage {
  constructor() { this._m = new Map(); }
  get length() { return this._m.size; }
  key(i) { return [...this._m.keys()][i] ?? null; }
  getItem(k) { k = String(k); return this._m.has(k) ? this._m.get(k) : null; }
  setItem(k, v) { this._m.set(String(k), String(v)); }
  removeItem(k) { this._m.delete(String(k)); }
  clear() { this._m.clear(); }
}
g.Storage = Storage; g.localStorage = new Storage(); g.sessionStorage = new Storage();
const NoopObserver = class { constructor(cb) { this.cb = cb; } observe() {} unobserve() {} disconnect() {} takeRecords() { return []; } };
g.ResizeObserver = g.PerformanceObserver = g.ReportingObserver = NoopObserver;
g.IntersectionObserver = class {
  constructor(cb) { this.cb = cb; }
  observe(el) {
    const cb = this.cb, self = this;
    g.setTimeout(() => { const r = el.getBoundingClientRect(); cb([{ target: el, isIntersecting: true, intersectionRatio: 1,
      boundingClientRect: r, intersectionRect: r, rootBounds: null, time: W.now() }], self); }, 0);
  }
  unobserve() {} disconnect() {} takeRecords() { return []; }
};
g.CSS = { supports: () => false, escape: s => String(s).replace(/([^\w-])/g, '\\$1') };
// fetch() and XMLHttpRequest: any method, text or binary bodies both ways, real
// status and headers. Requests run in the background (W.netStart) and finish from
// the timer step; without that (or for a synchronous XHR) they block (W.fetchText).
// No CORS checks (a thin native client); trackers are refused by the engine's blocklist.
const toBytes = s => { const a = new Uint8Array(s.length); for (let i = 0; i < s.length; i++) a[i] = s.charCodeAt(i) & 255; return a; };
const u8of = b => b instanceof ArrayBuffer ? new Uint8Array(b) : ArrayBuffer.isView(b) ? new Uint8Array(b.buffer, b.byteOffset, b.byteLength) : null;
const utf8 = s => W.utf8Encode(String(s));
const unutf8 = b => W.utf8Decode(b);
const hdrOf = (h, k) => { if (!h) return ''; if (typeof h.get === 'function') return h.get(k) || ''; for (const n of Object.keys(h)) if (n.toLowerCase() === k) return String(h[n]); return ''; };
const bodyText = b => b == null ? '' : (typeof b === 'string' ? b : (typeof g.URLSearchParams === 'function' && b instanceof g.URLSearchParams) ? b.toString() : String(b));
const netGet = (method, url, body, type) => {
  const m = String(method || 'GET').toUpperCase();
  if (m === 'GET' || m === 'HEAD') return W.fetchText(String(url));
  return W.fetchText(String(url), m, bodyText(body), type || (typeof g.URLSearchParams === 'function' && body instanceof g.URLSearchParams ? 'application/x-www-form-urlencoded' : ''));
};
const nets = new Map();
W.netDone = (h, status, url, type, headers, buf) => { const cb = nets.get(h); nets.delete(h); if (cb) cb(status, url, type, headers, buf); };
const NOSEND = /^(host|content-length|cookie|cookie2|connection|keep-alive|accept-encoding|accept-charset|user-agent|origin|referer|te|trailer|transfer-encoding|upgrade|date|dnt|expect|via|proxy-.*|sec-.*)$/i;
const hdrLines = h => {
  let s = '';
  const add = (k, v) => { k = String(k).trim(); if (!k || NOSEND.test(k)) return; s += k + ': ' + String(v).replace(/[\r\n]+/g, ' ') + '\r\n'; };
  if (!h) return s;
  if (typeof h.forEach === 'function' && !Array.isArray(h)) h.forEach((v, k) => add(k, v));
  else if (Array.isArray(h)) for (const e of h) add(e[0], e[1]);
  else for (const k of Object.keys(h)) add(k, h[k]);
  return s;
};
// What goes on the wire for a body, and the type it implies.
const wireBody = b => {
  if (b == null) return [null, ''];
  if (typeof b === 'string') return [b, 'text/plain;charset=UTF-8'];
  const u = u8of(b); if (u) return [u, ''];
  if (b instanceof g.Blob) return [b._b, b.type];
  if (b instanceof g.URLSearchParams) return [b.toString(), 'application/x-www-form-urlencoded;charset=UTF-8'];
  if (b instanceof g.FormData) return [b.toString(), 'application/x-www-form-urlencoded;charset=UTF-8'];
  return [String(b), 'text/plain;charset=UTF-8'];
};
// Start a request; cb(status, url, type, headers, ArrayBuffer). Returns a handle, -1 (refused), or 0 (cannot: use the blocking path).
const netReq = (method, url, headers, body, cb) => {
  const h = W.netStart(method, url, headers, body);
  if (h > 0) { nets.set(h, cb); return h; }
  if (h < 0) { g.setTimeout(() => cb(0, '', '', '', new ArrayBuffer(0)), 0); return -1; }
  return 0;
};
class Headers {
  constructor(init) {
    this.m = new Map();
    if (init instanceof Headers) init.forEach((v, k) => this.append(k, v));
    else if (Array.isArray(init)) for (const e of init) this.append(e[0], e[1]);
    else if (init && typeof init === 'object') for (const k of Object.keys(init)) this.append(k, init[k]);
  }
  get(k) { const v = this.m.get(String(k).toLowerCase()); return v === undefined ? null : v; }
  has(k) { return this.m.has(String(k).toLowerCase()); }
  set(k, v) { this.m.set(String(k).toLowerCase(), String(v)); }
  append(k, v) { k = String(k).toLowerCase(); const o = this.m.get(k); this.m.set(k, o === undefined ? String(v) : o + ', ' + String(v)); }
  delete(k) { this.m.delete(String(k).toLowerCase()); }
  forEach(f, t) { for (const [k, v] of [...this.m].sort((a, b) => a[0] < b[0] ? -1 : 1)) f.call(t, v, k, this); }
  getSetCookie() { return []; }
  entries() { return [...this.m].sort((a, b) => a[0] < b[0] ? -1 : 1)[Symbol.iterator](); }
  keys() { return [...this.m.keys()].sort()[Symbol.iterator](); }
  values() { return [...this.entries()].map(e => e[1])[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
}
g.Headers = Headers;
const parseHdrs = (text, type) => {
  const h = new Headers();
  for (const line of String(text || '').split(/\r?\n/)) { const i = line.indexOf(':'); if (i > 0) h.append(line.slice(0, i).trim(), line.slice(i + 1).trim()); }
  if (type && !h.has('content-type')) h.set('content-type', type);
  return h;
};
// A body: bytes (Uint8Array) underneath, read once.
const bodyMixin = {
  _take() { if (this.bodyUsed) return Promise.reject(new TypeError('Body has already been consumed.')); this.bodyUsed = true; return Promise.resolve(this._b); },
  text() { return this._take().then(unutf8); },
  json() { return this.text().then(JSON.parse); },
  arrayBuffer() { return this._take().then(b => b.slice().buffer); },
  bytes() { return this._take().then(b => b.slice()); },
  blob() { return this._take().then(b => new g.Blob([b], { type: (this.headers && this.headers.get('content-type')) || '' })); },
  formData() { return this.text().then(t => { const f = new g.FormData(); for (const [k, v] of new URLSearchParams(t)) f.append(k, v); return f; }); },
};
const streamOf = owner => {
  // One chunk, then done: enough for players that read a response as it comes.
  let sent = false;
  const reader = { read() { if (sent || owner.bodyUsed && !owner._streaming) return Promise.resolve({ done: true, value: undefined }); sent = true; owner.bodyUsed = true; return Promise.resolve({ done: false, value: owner._b.slice() }); },
    releaseLock() {}, cancel() { sent = true; return Promise.resolve(); }, closed: Promise.resolve() };
  return { locked: false, getReader() { owner._streaming = true; this.locked = true; return reader; }, cancel() { sent = true; return Promise.resolve(); },
    pipeTo() { return Promise.reject(new TypeError('not supported')); }, tee() { return [streamOf(owner), streamOf(owner)]; },
    [Symbol.asyncIterator]() { return { next: () => reader.read(), return: () => Promise.resolve({ done: true }) }; } };
};
const toBody = b => {
  if (b == null) return new Uint8Array(0);
  if (typeof b === 'string') return utf8(b);
  const u = u8of(b); if (u) return u.slice();
  if (b instanceof g.Blob) return b._b.slice();
  if (b instanceof g.URLSearchParams || b instanceof g.FormData) return utf8(b.toString());
  return utf8(String(b));
};
g.Response = class Response {
  constructor(body, init) {
    init = init || {}; this._b = toBody(body); this.bodyUsed = false;
    this.status = init.status === undefined ? 200 : init.status; this.ok = this.status >= 200 && this.status < 300;
    this.statusText = init.statusText || (this.ok ? 'OK' : ''); this.headers = init.headers instanceof Headers ? init.headers : new Headers(init.headers);
    if (typeof body === 'string' && !this.headers.has('content-type')) this.headers.set('content-type', 'text/plain;charset=UTF-8');
    this.url = init.url || ''; this.redirected = !!init.redirected; this.type = init.type || 'basic';
  }
  get body() { return this._body || (this._body = streamOf(this)); }
  clone() { if (this.bodyUsed) throw new TypeError('Response body is already used'); return new g.Response(this._b, { status: this.status, statusText: this.statusText, headers: new Headers(this.headers), url: this.url, redirected: this.redirected }); }
  static error() { return new g.Response(null, { status: 0, type: 'error' }); }
  static json(v, init) { const h = new Headers((init && init.headers) || {}); h.set('content-type', 'application/json'); return new g.Response(JSON.stringify(v), Object.assign({}, init, { headers: h })); }
  static redirect(u, s) { const h = new Headers(); h.set('location', String(u)); return new g.Response(null, { status: s || 302, headers: h }); }
};
Object.assign(g.Response.prototype, bodyMixin);
g.Request = class Request {
  constructor(u, o) {
    o = o || {};
    const from = u instanceof g.Request ? u : null;
    this.url = from ? from.url : new URL(String(u), curUrl).href;
    this.method = String(o.method || (from && from.method) || 'GET').toUpperCase();
    this.headers = new Headers(o.headers || (from && from.headers));
    this._raw = o.body !== undefined ? o.body : from ? from._raw : null;
    this._b = toBody(this._raw); this.bodyUsed = false;
    this.signal = o.signal || (from && from.signal) || null;
    this.credentials = o.credentials || 'same-origin'; this.mode = o.mode || 'cors'; this.cache = o.cache || 'default';
    this.redirect = o.redirect || 'follow'; this.referrer = 'about:client'; this.keepalive = !!o.keepalive; this.priority = o.priority || 'auto';
  }
  clone() { return new g.Request(this); }
};
Object.assign(g.Request.prototype, bodyMixin);
const abortErr = s => (s && s.reason) || new g.DOMException('The operation was aborted.', 'AbortError');
g.fetch = (input, opts) => {
  opts = opts || {};
  let req;
  try { req = new g.Request(input, opts); } catch (e) { return Promise.reject(new TypeError(String(e && e.message || e))); }
  const signal = req.signal;
  return new Promise((resolve, reject) => {
    if (signal && signal.aborted) return reject(abortErr(signal));
    const url = req.url, method = req.method;
    if (url.startsWith('blob:')) {
      const o = objUrls.get(url);
      return o instanceof g.Blob ? resolve(new g.Response(o, { url, headers: { 'content-type': o.type } })) : reject(new TypeError('Failed to fetch'));
    }
    const [wire, implied] = method === 'GET' || method === 'HEAD' ? [null, ''] : wireBody(req._raw);
    if (implied && !req.headers.has('content-type')) req.headers.set('content-type', implied);
    let h = 0;
    if (!url.startsWith('data:')) h = netReq(method, url, hdrLines(req.headers), wire, (status, furl, type, hdrs, buf) => {
      if (signal) signal.removeEventListener('abort', onAbort);
      if (!status) return reject(new TypeError('Failed to fetch'));
      resolve(new g.Response(new Uint8Array(buf), { status, statusText: status === 200 ? 'OK' : '', url: furl || url, redirected: !!furl && furl !== url, headers: parseHdrs(hdrs, type) }));
    });
    const onAbort = () => { if (h > 0) { W.netCancel(h); nets.delete(h); } reject(abortErr(signal)); };
    if (h !== 0) { if (signal) signal.addEventListener('abort', onAbort); return; }
    g.setTimeout(() => {            // the blocking path (data: URLs, or a platform without background requests)
      const body = netGet(method, url, typeof wire === 'string' ? wire : wire ? unutf8(wire) : null, req.headers.get('content-type') || '');
      if (body === null) reject(new TypeError('Failed to fetch'));
      else resolve(new g.Response(body, { status: 200, url, headers: { 'content-type': /^\s*[\[{]/.test(body) ? 'application/json' : 'text/html' } }));
    }, 0);
  });
};
g.XMLHttpRequest = class XMLHttpRequest {
  constructor() {
    this.readyState = 0; this.status = 0; this.statusText = ''; this.responseText = ''; this.response = ''; this.responseType = '';
    this.responseURL = ''; this.responseXML = null; this.timeout = 0; this.withCredentials = false; this._l = {}; this._h = new Headers(); this._rh = new Headers();
    const up = this.upload = { _l: {}, addEventListener(t, f) { (this._l[t] = this._l[t] || []).push(f); }, removeEventListener() {} };
    void up;
  }
  open(method, url, async) { this._m = String(method || 'GET').toUpperCase(); this._u = new URL(String(url), curUrl).href; this._async = async !== false; this._abort = false; this._h = new Headers(); this.readyState = 1; this._fire('readystatechange'); }
  _on(t, f) { (this._l[t] = this._l[t] || []).push(f); }
  addEventListener(t, f) { if (f) this._on(t, f); }
  removeEventListener(t, f) { const a = this._l[t]; if (a) { const i = a.indexOf(f); if (i >= 0) a.splice(i, 1); } }
  dispatchEvent(e) { this._fire(e.type, e); return true; }
  _fire(t, e) {
    e = e || new g.ProgressEvent(t, { lengthComputable: false, loaded: 0, total: 0 }); e.target = e.currentTarget = this;
    try { if (typeof this['on' + t] === 'function') this['on' + t](e); } catch (x) { report(x); }
    for (const f of (this._l[t] || []).slice()) { try { typeof f === 'function' ? f.call(this, e) : f.handleEvent(e); } catch (x) { report(x); } }
  }
  _finish(status, furl, type, hdrs, bytes) {
    if (this._abort) return;
    if (this._timer) g.clearTimeout(this._timer);
    this.readyState = 2; this.status = status; this.statusText = status === 200 ? 'OK' : ''; this.responseURL = furl || this._u;
    this._rh = parseHdrs(hdrs, type);
    this._fire('readystatechange');
    if (!status) { this.readyState = 4; this._fire('readystatechange'); this._fire('error'); this._fire('loadend'); return; }
    this.readyState = 3; this._fire('readystatechange');
    const rt = this.responseType, n = bytes.byteLength;
    if (rt === 'arraybuffer') this.response = bytes.slice().buffer;
    else if (rt === 'blob') this.response = new g.Blob([bytes], { type: this._rh.get('content-type') || '' });
    else {
      const text = unutf8(bytes);
      if (rt === '' || rt === 'text') { this.responseText = text; this.response = text; }
      else if (rt === 'json') { try { this.response = JSON.parse(text); } catch (e) { this.response = null; } }
      else if (rt === 'document') { this.response = this.responseXML = new g.DOMParser().parseFromString(text, 'text/html'); }
      else this.response = text;
    }
    this._fire('progress', new g.ProgressEvent('progress', { lengthComputable: true, loaded: n, total: n }));
    this.readyState = 4; this._fire('readystatechange');
    this._fire('load', new g.ProgressEvent('load', { lengthComputable: true, loaded: n, total: n }));
    this._fire('loadend', new g.ProgressEvent('loadend', { lengthComputable: true, loaded: n, total: n }));
  }
  send(data) {
    const method = this._m, url = this._u;
    const [wire, implied] = method === 'GET' || method === 'HEAD' ? [null, ''] : wireBody(data);
    if (implied && !this._h.has('content-type')) this._h.set('content-type', implied);
    this._fire('loadstart');
    if (url.startsWith('blob:')) { const o = objUrls.get(url); g.setTimeout(() => o instanceof g.Blob ? this._finish(200, url, o.type, '', o._b) : this._finish(0, url, '', '', new Uint8Array(0)), 0); return; }
    if (this._async && !url.startsWith('data:')) {
      this._h_ = netReq(method, url, hdrLines(this._h), wire, (st, fu, ty, hd, buf) => this._finish(st, fu, ty, hd, new Uint8Array(buf)));
      if (this._h_ !== 0) {
        if (this.timeout > 0) this._timer = g.setTimeout(() => { if (this.readyState === 4) return; this.abort(true); this._fire('timeout'); this._fire('loadend'); }, this.timeout);
        return;
      }
    }
    const run = () => {
      if (this._abort) return;
      const body = netGet(method, url, typeof wire === 'string' ? wire : wire ? unutf8(wire) : null, this._h.get('content-type') || '');
      if (body === null) this._finish(0, url, '', '', new Uint8Array(0));
      else this._finish(200, url, /^\s*[\[{]/.test(body) ? 'application/json' : 'text/html', '', utf8(body));
    };
    if (this._async) g.setTimeout(run, 0); else run();
  }
  setRequestHeader(k, v) { this._h.append(k, v); }
  abort(quiet) {
    this._abort = true;
    if (this._h_ > 0) { W.netCancel(this._h_); nets.delete(this._h_); this._h_ = 0; }
    if (this.readyState > 0 && this.readyState < 4) { this.readyState = 4; this.status = 0; if (!quiet) { this._fire('readystatechange'); this._fire('abort'); this._fire('loadend'); } }
    this.readyState = 0;
  }
  getAllResponseHeaders() { let s = ''; this._rh.forEach((v, k) => { s += k + ': ' + v + '\r\n'; }); return s; }
  getResponseHeader(k) { return this._rh.get(k); }
  overrideMimeType() {}
};
Object.assign(g.XMLHttpRequest, { UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4 });
g.WebSocket = g.EventSource = class { constructor() { g.setTimeout(() => { if (this.onerror) this.onerror(new Event('error')); }, 0); } send() {} close() {} addEventListener() {} removeEventListener() {} };
g.Worker = g.SharedWorker = class { postMessage() {} terminate() {} addEventListener() {} };
g.BroadcastChannel = class { postMessage() {} close() {} addEventListener() {} };
g.Image = function () { return doc.createElement('img'); };
const rnd = n => new Uint8Array(W.random(n));
g.crypto = {
  getRandomValues(a) { new Uint8Array(a.buffer, a.byteOffset, a.byteLength).set(rnd(a.byteLength)); return a; },
  randomUUID() {
    const b = rnd(16); b[6] = (b[6] & 15) | 64; b[8] = (b[8] & 63) | 128;
    const h = [...b].map(x => x.toString(16).padStart(2, '0')).join('');
    return h.slice(0, 8) + '-' + h.slice(8, 12) + '-' + h.slice(12, 16) + '-' + h.slice(16, 20) + '-' + h.slice(20);
  },
  subtle: {},
};
g.MessageChannel = class MessageChannel {
  constructor() {
    const port = () => ({ onmessage: null, _l: [], _other: null,
      postMessage(d) {
        const o = this._other;
        g.setTimeout(() => { const e = new g.MessageEvent('message', { data: d }); if (typeof o.onmessage === 'function') guard(o.onmessage, o, e); for (const f of o._l.slice()) guard(f, o, e); }, 0);
      },
      addEventListener(t, f) { if (t === 'message' && f) this._l.push(f); },
      removeEventListener(t, f) { const i = this._l.indexOf(f); if (i >= 0) this._l.splice(i, 1); },
      start() {}, close() {} });
    this.port1 = port(); this.port2 = port(); this.port1._other = this.port2; this.port2._other = this.port1;
  }
};
g.postMessage = d => { g.setTimeout(() => g.dispatchEvent(new g.MessageEvent('message', { data: d, origin: loc.origin, source: g })), 0); };
if (!g.structuredClone) g.structuredClone = v => v === undefined ? undefined : JSON.parse(JSON.stringify(v));
g.reportError = e => report(e);
// ---- more of the surface scripts expect to find ----
const zeroRect = { x: 0, y: 0, top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0, toJSON() { return this; } };
const nRect = P.getBoundingClientRect;
P.getBoundingClientRect = function () { try { return nRect.call(this) || zeroRect; } catch (e) { return zeroRect; } };
def(P, 'attributes', function () {
  const el = this, names = el.nodeType === 1 ? el.getAttributeNames() : [];
  const list = names.map(n => ({ name: n, localName: n, nodeName: n, value: el.getAttribute(n), nodeValue: el.getAttribute(n), specified: true, ownerElement: el, namespaceURI: null, prefix: null }));
  for (const a of list) if (!(a.name in list)) list[a.name] = a;
  list.item = i => list[i] ?? null;
  list.getNamedItem = n => list.find(a => a.name === String(n).toLowerCase()) ?? null;
  list.setNamedItem = a => { el.setAttribute(a.name, a.value); };
  list.removeNamedItem = n => { el.removeAttribute(n); };
  return list;
});
P.getAttributeNode = function (n) { return this.attributes.getNamedItem(n); };
P.hasAttributes = function () { return this.nodeType === 1 && this.getAttributeNames().length > 0; };
P.getRootNode = function () { let n = this; while (n.parentNode) n = n.parentNode; return n; };
P.lookupNamespaceURI = P.lookupPrefix = () => null;
P.isDefaultNamespace = () => true;
P.checkValidity = P.reportValidity = () => true;
P.setCustomValidity = function () {};
P.getContext = () => null;             // <canvas>: no drawing surface
// <audio> and <video> play through CareOS's player (WAV, FLAC, MP3, AAC, Opus,
// Vorbis, AC-3; H.264, HEVC, MPEG-4 Part 2, VP8, VP9, Theora -- not AV1). A file
// (src) plays only after the user clicked or typed on the page -- except a muted
// video, which may start by itself as in other browsers. A page's own player
// (YouTube's) feeds it through Media Source Extensions instead: MediaSource /
// SourceBuffer below.
const VIDEO_CODEC = /^(avc1|avc3|vp8|vp9|vp09|theora|hvc1|hev1|mp4v)/, AUDIO_CODEC = /^(mp4a|opus|vorbis|flac|mp3|\.mp3|ac-3|ec-3)/;
// What CareOS can decode, and fast enough: up to 720p at 30 frames, no HDR.
const typeOk = (t, mse) => {
  t = String(t).toLowerCase().trim();
  const m = /^(video|audio)\/([a-z0-9.+-]+)/.exec(t);
  if (!m) return false;
  const cont = m[2];
  if (mse && cont !== 'mp4' && cont !== 'webm') return false;
  if (!mse && !/^(mp4|webm|ogg|mpeg|mp3|wav|wave|x-wav|flac|x-flac|aac|x-m4a|mp4a-latm|quicktime)$/.test(cont)) return false;
  const num = k => { const r = new RegExp('[;\\s]' + k + '\\s*=\\s*"?([0-9.]+)').exec(t); return r ? +r[1] : 0; };
  if (num('width') > 1280 || num('height') > 720 || num('framerate') > 31 || /eotf\s*=\s*"?(smpte2084|arib-std-b67)/.test(t)) return false;
  const c = /codecs\s*=\s*"?([^";]*)/.exec(t);
  if (!c) return true;
  return c[1].split(',').every(x => { x = x.trim(); return x === '' || VIDEO_CODEC.test(x) || AUDIO_CODEC.test(x); });
};
P.canPlayType = t => typeOk(t, false) ? (/codecs/i.test(String(t)) ? 'probably' : 'maybe') : '';
const isMedia = el => el && el.nodeType === 1 && (el.localName === 'video' || el.localName === 'audio');
let activated = false;                    // the user has clicked or typed on this page (sticky activation)
g.navigator.userActivation = { get hasBeenActive() { return activated; }, get isActive() { return gesture; } };
const mevt = (el, t) => { const e = new Event(t); e.target = el; fire(el, e); };
class TimeRanges {
  constructor(r) { this._r = r || []; }
  get length() { return this._r.length >> 1; }
  start(i) { if (i < 0 || i >= this.length) throw new g.DOMException('Index out of range', 'IndexSizeError'); return this._r[2 * i]; }
  end(i) { if (i < 0 || i >= this.length) throw new g.DOMException('Index out of range', 'IndexSizeError'); return this._r[2 * i + 1]; }
}
g.TimeRanges = TimeRanges;
g.MediaError = class MediaError { constructor(code, msg) { this.code = code; this.message = msg || ''; } };
Object.assign(g.MediaError, { MEDIA_ERR_ABORTED: 1, MEDIA_ERR_NETWORK: 2, MEDIA_ERR_DECODE: 3, MEDIA_ERR_SRC_NOT_SUPPORTED: 4 });
const evTarget = { addEventListener: addL, removeEventListener: remL, dispatchEvent(ev) { if (!ev.target) ev.target = this; fire(this, ev); return !ev.defaultPrevented; } };
const oevt = (o, t) => { const e = new Event(t); e.target = o; fire(o, e); };
const badState = () => new g.DOMException('The object is in an invalid state.', 'InvalidStateError');

class SourceBufferList {
  constructor() { this._a = []; this.onaddsourcebuffer = this.onremovesourcebuffer = null; }
  get length() { return this._a.length; }
  _add(sb) { this._a.push(sb); this[this._a.length - 1] = sb; oevt(this, 'addsourcebuffer'); }
  _remove(sb) { const i = this._a.indexOf(sb); if (i < 0) return; this._a.splice(i, 1); for (let k = 0; k <= this._a.length; k++) { if (k < this._a.length) this[k] = this._a[k]; else delete this[k]; } oevt(this, 'removesourcebuffer'); }
  [Symbol.iterator]() { return this._a[Symbol.iterator](); }
}
Object.assign(SourceBufferList.prototype, evTarget);
class SourceBuffer {
  constructor(ms, i, t) {
    this._ms = ms; this._i = i; this._type = String(t); this.updating = false; this.mode = 'segments'; this.timestampOffset = 0;
    this.appendWindowStart = 0; this.appendWindowEnd = Infinity; this.audioTracks = []; this.videoTracks = []; this.textTracks = [];
    this.onupdatestart = this.onupdate = this.onupdateend = this.onerror = this.onabort = null;
  }
  get buffered() { const ms = this._ms; return new TimeRanges(ms._sid >= 0 && ms._sbs.includes(this) ? W.mseBuffered(ms._sid, this._i) : []); }
  _run(work) {
    this.updating = true; oevt(this, 'updatestart');
    this._pend = g.setTimeout(() => {
      this._pend = 0;
      if (!this.updating) return;
      let err = false;
      try { err = work() === false; } catch (e) { err = true; }
      this.updating = false;
      oevt(this, err ? 'error' : 'update'); oevt(this, 'updateend');
      const el = this._ms._el; if (el) mediaPump(el, true);
    }, 0);
  }
  appendBuffer(data) {
    const ms = this._ms;
    if (this.updating || !ms._sbs.includes(this) || ms.readyState === 'closed') throw badState();
    const u = u8of(data);
    if (!u) throw new TypeError('appendBuffer: not a BufferSource');
    if (ms.readyState === 'ended') { ms.readyState = 'open'; W.mseEnded(ms._sid, false); oevt(ms, 'sourceopen'); }
    const el = ms._el;
    const r = W.mseAppend(ms._sid, this._i, u, el ? el.currentTime : 0);
    if (r === -2) throw new g.DOMException('The SourceBuffer is full, and cannot free space to append additional buffers.', 'QuotaExceededError');
    this._run(() => r === 0);
    if (r === -1 && el) g.setTimeout(() => { el.__err = new g.MediaError(3, 'CareOS could not read this media'); mevt(el, 'error'); }, 0);
  }
  appendBufferAsync(d) { return new Promise((res, rej) => { try { this.appendBuffer(d); this.addEventListener('updateend', () => res(), { once: true }); } catch (e) { rej(e); } }); }
  remove(start, end) {
    const ms = this._ms;
    if (this.updating || !ms._sbs.includes(this) || ms.readyState === 'closed') throw badState();
    if (ms.readyState === 'ended') { ms.readyState = 'open'; W.mseEnded(ms._sid, false); oevt(ms, 'sourceopen'); }
    this._run(() => { W.mseRemove(ms._sid, this._i, +start, +end); });
  }
  abort() {
    if (this.updating) { if (this._pend) g.clearTimeout(this._pend); this._pend = 0; this.updating = false; oevt(this, 'abort'); oevt(this, 'updateend'); }
    if (this._ms._sid >= 0) W.mseAbort(this._ms._sid, this._i);
    this.appendWindowStart = 0; this.appendWindowEnd = Infinity;
  }
  changeType(t) { if (!typeOk(t, true)) throw new g.DOMException('Unsupported type', 'NotSupportedError'); this._type = String(t); }
}
Object.assign(SourceBuffer.prototype, evTarget);
class MediaSource {
  constructor() {
    this.readyState = 'closed'; this._dur = NaN; this._sid = -1; this._el = null; this._sbs = [];
    this.sourceBuffers = new SourceBufferList(); this.activeSourceBuffers = this.sourceBuffers;
    this.onsourceopen = this.onsourceended = this.onsourceclose = null;
  }
  static isTypeSupported(t) { return typeOk(t, true); }
  static get canConstructInDedicatedWorker() { return false; }
  get duration() { return this._dur; }
  set duration(d) {
    d = +d;
    if (this.readyState !== 'open' || this._sbs.some(s => s.updating)) throw badState();
    if (this._dur === d) return;
    this._dur = d; W.mseDuration(this._sid, isFinite(d) ? d : 0);
    if (this._el) mevt(this._el, 'durationchange');
  }
  addSourceBuffer(t) {
    if (!typeOk(t, true)) throw new g.DOMException('The type provided (' + t + ') is unsupported.', 'NotSupportedError');
    if (this.readyState !== 'open') throw badState();
    const i = W.mseAdd(this._sid, String(t));
    if (i < 0) throw new g.DOMException('This MediaSource has reached the limit of SourceBuffer objects it can handle.', 'QuotaExceededError');
    const sb = new SourceBuffer(this, i, t);
    this._sbs.push(sb); this.sourceBuffers._add(sb);
    return sb;
  }
  removeSourceBuffer(sb) {
    const i = this._sbs.indexOf(sb);
    if (i < 0) throw new g.DOMException('The SourceBuffer is not in this MediaSource', 'NotFoundError');
    sb.abort(); this._sbs.splice(i, 1); this.sourceBuffers._remove(sb);
  }
  endOfStream(err) {
    if (this.readyState !== 'open' || this._sbs.some(s => s.updating)) throw badState();
    this.readyState = 'ended'; W.mseEnded(this._sid, !err);
    if (!err && this._el && !isFinite(this._dur)) {   // the duration becomes the end of what is buffered
      const b = this._el.buffered; if (b.length) { this._dur = b.end(b.length - 1); W.mseDuration(this._sid, this._dur); }
    }
    g.setTimeout(() => oevt(this, 'sourceended'), 0);
    if (err && this._el) { this._el.__err = new g.MediaError(err === 'network' ? 2 : 3); g.setTimeout(() => mevt(this._el, 'error'), 0); }
  }
  setLiveSeekableRange() {} clearLiveSeekableRange() {}
  _attach(el) {
    this._sid = W.mseCreate();
    if (this._sid < 0) { el.__err = new g.MediaError(4, 'no more media sessions'); g.setTimeout(() => mevt(el, 'error'), 0); return; }
    this._el = el; this.readyState = 'open';
    g.setTimeout(() => { if (this._el === el) oevt(this, 'sourceopen'); }, 0);
  }
  _detach() {
    if (this._sid >= 0) W.mseFree(this._sid);
    this._sid = -1; this._el = null; this._sbs = [];
    for (const sb of [...this.sourceBuffers._a]) this.sourceBuffers._remove(sb);
    if (this.readyState !== 'closed') { this.readyState = 'closed'; g.setTimeout(() => oevt(this, 'sourceclose'), 0); }
  }
}
Object.assign(MediaSource.prototype, evTarget);
g.MediaSource = MediaSource; g.SourceBuffer = SourceBuffer; g.SourceBufferList = SourceBufferList;
g.ManagedMediaSource = undefined;

// A media element fed by a MediaSource: its state, and the events a page's player waits for.
function mediaDetach(el) {
  if (el.__ms) {
    if (el.__started) W.mediaCtl(5, 0);
    el.__ms._detach();
  }
  if (el.__pump) { g.clearInterval(el.__pump); el.__pump = 0; }
  el.__ms = null; el.__msUrl = ''; el.__started = false; el.__rs = 0; el.__seeking = false; el.__ended = false;
  el.__pos = 0; el.__err = null; el.__want = false; el.__waiting = false; el.__playingSent = false;
}
function mediaAttach(el, ms, url) {
  mediaDetach(el);
  el.__ms = ms; el.__msUrl = url || ''; el.__paused = true; el.__pos = 0;
  ms._attach(el);
  mevt(el, 'emptied'); mevt(el, 'loadstart');
  el.__pump = g.setInterval(() => mediaPump(el, false), 250);
}
const bufOf = el => {               // what every SourceBuffer has: the intersection of their ranges
  const ms = el.__ms; if (!ms || ms._sid < 0 || !ms._sbs.length) return [];
  let acc = null;
  for (const sb of ms._sbs) {
    const r = W.mseBuffered(ms._sid, sb._i);
    if (acc === null) { acc = r; continue; }
    const out = [];
    for (let i = 0; i < acc.length; i += 2) for (let k = 0; k < r.length; k += 2) {
      const a = Math.max(acc[i], r[k]), b = Math.min(acc[i + 1], r[k + 1]);
      if (b > a) out.push(a, b);
    }
    acc = out;
  }
  return acc || [];
};
function mediaPump(el, fromAppend) {
  const ms = el.__ms;
  if (!ms || ms._sid < 0) return;
  const info = el.__started ? W.mediaInfo(el) : null;
  if (el.__started && !info && !el.__ended) el.__started = false;   // the player stopped (another video took it)
  if (!el.__rs && ms._sbs.length && ms._sbs.every(sb => W.mseInfo(ms._sid, sb._i)[0])) {
    for (const sb of ms._sbs) { const i = W.mseInfo(ms._sid, sb._i); if (i[3]) { el.__vw = i[1]; el.__vh = i[2]; } }
    el.__rs = 1;
    if (isFinite(ms._dur)) mevt(el, 'durationchange');
    mevt(el, 'loadedmetadata'); if (el.__vw) mevt(el, 'resize');
  }
  if (!el.__rs) return;
  const t = el.currentTime, r = bufOf(el);
  let ahead = 0;
  for (let i = 0; i < r.length; i += 2) if (r[i] <= t + 0.25 && r[i + 1] > t) ahead = r[i + 1] - t;
  const end = ms.readyState === 'ended';
  const rs = ahead > 0.3 || (end && r.length) ? (ahead > 4 || end ? 4 : 3) : 1;
  const old = el.__rs;
  if (rs >= 2 && old < 2) mevt(el, 'loadeddata');
  if (rs >= 3 && old < 3) mevt(el, 'canplay');
  if (rs >= 4 && old < 4) mevt(el, 'canplaythrough');
  el.__rs = Math.max(1, Math.max(rs, old >= 2 ? 2 : 1));
  if (rs >= 3) el.__rs = rs;
  // seeking finishes once the new place is buffered
  if (el.__seeking && (rs >= 3 || (info && !info.buffering && Math.abs(info.pos - el.__pos) < 1.5))) {
    el.__seeking = false; mevt(el, 'seeked'); mevt(el, 'timeupdate');
  }
  // start the player once there is something to play
  if (el.__want && !el.__paused && rs >= 3 && !el.__started) {
    el.__want = false;
    const muted = el.muted;
    if (W.msePlay(ms._sid, el, muted ? 3 : 2, el.__pos)) {
      el.__started = true; el.__playingSent = false;
      if (el.__vol !== undefined) W.mediaCtl(3, el.__vol);
    } else { el.__paused = true; mevt(el, 'pause'); }
  }
  if (info && !el.__paused) {
    if (info.ended || (end && r.length && t >= r[r.length - 1] - 0.15 && !info.active)) {
      if (!el.__ended) {
        if (el.loop) { el.currentTime = 0; }
        else { el.__ended = true; el.__paused = true; el.__pos = el.duration || t; mevt(el, 'timeupdate'); mevt(el, 'pause'); mevt(el, 'ended'); }
      }
    } else if (info.buffering || rs < 2) {
      if (!el.__waiting) { el.__waiting = true; mevt(el, 'waiting'); }
    } else {
      if (el.__waiting || !el.__playingSent) { el.__waiting = false; el.__playingSent = true; mevt(el, 'playing'); }
      if (!fromAppend) mevt(el, 'timeupdate');
    }
  }
  if (!fromAppend && (el.__lastBuf || 0) !== (r.length ? r[r.length - 1] : 0)) { el.__lastBuf = r.length ? r[r.length - 1] : 0; mevt(el, 'progress'); }
}
// src / srcObject / setAttribute('src', blob URL) / removeAttribute('src')
const srcDesc = Object.getOwnPropertyDescriptor(P, 'src');
def(P, 'src', function () { return isMedia(this) && this.__ms ? this.__msUrl : srcDesc.get.call(this); }, function (v) {
  v = String(v);
  if (isMedia(this)) {
    const o = objUrls.get(v);
    if (o instanceof MediaSource) { N.removeAttribute.call(this, 'src'); mediaAttach(this, o, v); return; }
    if (this.__ms) mediaDetach(this);
  }
  srcDesc.set.call(this, v);
});
def(P, 'srcObject', function () { return this.__ms && !this.__msUrl ? this.__ms : null; }, function (v) {
  if (!isMedia(this)) return;
  if (v instanceof MediaSource) mediaAttach(this, v, '');
  else if (this.__ms) mediaDetach(this);
});
def(P, 'currentSrc', function () { return isMedia(this) ? (this.__ms ? this.__msUrl : this.src) : ''; });
{
  const sa = P.setAttribute, ra = P.removeAttribute;
  P.setAttribute = function (a, v) {
    if (isMedia(this) && String(a).toLowerCase() === 'src') { const o = objUrls.get(String(v)); if (o instanceof MediaSource) { mediaAttach(this, o, String(v)); return; } if (this.__ms) mediaDetach(this); }
    return sa.call(this, a, v);
  };
  P.removeAttribute = function (a) {
    if (isMedia(this) && String(a).toLowerCase() === 'src' && this.__ms) { mediaDetach(this); mevt(this, 'emptied'); }
    return ra.call(this, a);
  };
}
P.play = function () {
  if (!isMedia(this)) return Promise.reject(new TypeError('not a media element'));
  const video = this.localName === 'video', muted = this.muted;
  if (this.__ms) {
    W.log('media: play() ' + (gesture || activated || muted ? 'allowed' : 'refused: no click yet') + (muted ? ' (muted)' : ''));
    if (!(gesture || activated || muted)) return Promise.reject(new g.DOMException("play() failed because the user didn't interact with the document first.", 'NotAllowedError'));
    if (this.__ended) { this.__ended = false; this.currentTime = 0; }
    const was = this.__paused;
    this.__paused = false;
    if (this.__started && W.mediaInfo(this)) W.mediaCtl(1, 0);
    else this.__want = true;
    if (was) mevt(this, 'play');
    mediaPump(this, true);
    return Promise.resolve();
  }
  let srcEl = this.getAttribute('src') ? this : null;
  if (!srcEl && this.querySelectorAll) {
    for (const s of this.querySelectorAll('source[src]')) { if (!s.type || this.canPlayType(s.type)) { srcEl = s; break; } }
  }
  const src = srcEl ? srcEl.src : '';
  if (src && (gesture || activated || (video && muted)) && W.mediaPlay(src, this, video ? (muted ? 3 : 2) : 1)) {
    this.__playing = true;
    g.setTimeout(() => { this.dispatchEvent(new Event('play')); this.dispatchEvent(new Event('playing')); }, 0);
    return Promise.resolve();
  }
  return Promise.reject(new g.DOMException('The element has no supported sources.', 'NotSupportedError'));
};
P.pause = function () {
  if (this.__ms) {
    if (this.__paused) return;
    this.__paused = true; this.__want = false;
    if (this.__started) W.mediaCtl(1, 1);
    mevt(this, 'timeupdate'); mevt(this, 'pause');
    return;
  }
  if (this.__playing) { this.__playing = false; W.mediaCtl(1, 1); this.dispatchEvent(new Event('pause')); }
};
P.load = function () { if (this.__ms) { const ms = this.__ms, u = this.__msUrl; mediaDetach(this); if (ms.readyState === 'closed' && u) {} } };
P.fastSeek = function (t) { this.currentTime = t; };
P.getVideoPlaybackQuality = function () {
  const i = W.mediaInfo(this);
  return { creationTime: W.now(), totalVideoFrames: i ? i.shown + i.dropped : 0, droppedVideoFrames: i ? i.dropped : 0, corruptedVideoFrames: 0, totalFrameDelay: 0 };
};
def(P, 'paused', function () { if (this.__ms) return this.__paused !== false; const s = W.mediaInfo(this); return s ? s.paused : !this.__playing; });
def(P, 'currentTime', function () {
  if (this.__ms) { if (this.__seeking || !this.__started || this.__ended) return this.__pos || 0; const i = W.mediaInfo(this); if (i && !i.ended) this.__pos = i.pos; return this.__pos || 0; }
  const s = W.mediaInfo(this); return s ? s.pos : 0;
}, function (v) {
  v = +v; if (!isFinite(v) || v < 0) v = 0;
  if (this.__ms) {
    this.__pos = v; this.__ended = false; this.__seeking = true;
    mevt(this, 'seeking');
    if (this.__started) W.mediaCtl(2, v);
    g.setTimeout(() => mediaPump(this, true), 0);
    return;
  }
  if (W.mediaInfo(this)) W.mediaCtl(2, v);
});
def(P, 'duration', function () {
  if (this.__ms) return this.__ms._dur;
  const s = W.mediaInfo(this); return s && s.dur > 0 ? s.dur : NaN;
});
def(P, 'ended', function () { if (this.__ms) return !!this.__ended; const s = W.mediaInfo(this); return !!(s && s.ended); });
def(P, 'seeking', function () { return !!this.__seeking; });
def(P, 'buffered', function () { return new TimeRanges(this.__ms ? bufOf(this) : []); });
def(P, 'seekable', function () { const d = this.duration; return new TimeRanges(isFinite(d) && d > 0 ? [0, d] : []); });
def(P, 'played', function () { return new TimeRanges([]); });
def(P, 'networkState', function () { return this.__ms ? 2 : this.__playing ? 2 : 1; });
def(P, 'error', function () { return this.__err || null; });
def(P, 'videoWidth', function () { const i = W.mediaInfo(this); return (i && i.vw) || this.__vw || 0; });
def(P, 'videoHeight', function () { const i = W.mediaInfo(this); return (i && i.vh) || this.__vh || 0; });
def(P, 'playbackRate', function () { return this.__rate || 1; }, function (v) { if (+v > 0 && +v !== (this.__rate || 1)) { this.__rate = 1; mevt(this, 'ratechange'); } });
def(P, 'defaultPlaybackRate', function () { return 1; }, () => {});
def(P, 'preservesPitch', () => true, () => {});
def(P, 'volume', function () { return this.__vol === undefined ? 1 : this.__vol; }, function (v) {
  v = +v; if (!(v >= 0 && v <= 1)) throw new g.DOMException('The volume provided is outside the range [0, 1].', 'IndexSizeError');
  if (v === this.__vol) return;
  this.__vol = v; if (W.mediaInfo(this)) W.mediaCtl(3, v); mevt(this, 'volumechange');
});
def(P, 'muted', function () { return this.__muted !== undefined ? this.__muted : !!(this.hasAttribute && this.hasAttribute('muted')); }, function (v) {
  v = !!v; if (v === this.muted) { this.__muted = v; return; }
  this.__muted = v; if (W.mediaInfo(this)) W.mediaCtl(4, v ? 1 : 0); mevt(this, 'volumechange');
});
def(P, 'defaultMuted', function () { return this.hasAttribute('muted'); }, function (v) { v ? this.setAttribute('muted', '') : this.removeAttribute('muted'); });
boolProp('autoplay', 'autoplay'); boolProp('loop', 'loop'); boolProp('controls', 'controls'); boolProp('playsInline', 'playsinline');
attrProp('preload', 'preload'); attrProp('poster', 'poster'); attrProp('crossOrigin', 'crossorigin');
const noTracks = () => { const a = []; Object.assign(a, evTarget); a.getTrackById = () => null; a.onaddtrack = a.onremovetrack = a.onchange = null; return a; };
def(P, 'textTracks', function () { return this.__tt || (this.__tt = noTracks()); });
def(P, 'audioTracks', function () { return this.__at || (this.__at = noTracks()); });
def(P, 'videoTracks', function () { return this.__vt || (this.__vt = noTracks()); });
P.addTextTrack = function () { return { mode: 'disabled', cues: [], activeCues: [], addCue() {}, removeCue() {}, addEventListener() {}, removeEventListener() {} }; };
P.setMediaKeys = () => Promise.reject(new g.DOMException('CareOS has no DRM', 'NotSupportedError'));
def(P, 'mediaKeys', () => null);
P.captureStream = () => { throw new g.DOMException('not supported', 'NotSupportedError'); };
P.requestPictureInPicture = () => Promise.reject(new g.DOMException('not supported', 'NotSupportedError'));
def(P, 'disablePictureInPicture', () => true, () => {});
for (const [k, v] of Object.entries({ HAVE_NOTHING: 0, HAVE_METADATA: 1, HAVE_CURRENT_DATA: 2, HAVE_FUTURE_DATA: 3, HAVE_ENOUGH_DATA: 4,
  NETWORK_EMPTY: 0, NETWORK_IDLE: 1, NETWORK_LOADING: 2, NETWORK_NO_SOURCE: 3 })) { P[k] = v; g.HTMLMediaElement[k] = v; }
for (const n of ['play', 'pause', 'ended', 'canplay', 'canplaythrough', 'loadeddata', 'loadedmetadata', 'loadstart', 'timeupdate', 'volumechange',
  'playing', 'waiting', 'seeking', 'seeked', 'durationchange', 'progress', 'ratechange', 'emptied', 'stalled', 'suspend', 'resize', 'encrypted', 'waitingforkey'])
  if (!Object.getOwnPropertyDescriptor(P, 'on' + n)) def(P, 'on' + n, function () { return (this.__h && this.__h[n]) || null; }, function (v) { (this.__h || (this.__h = {}))[n] = typeof v === 'function' ? v : null; });
def(P, 'readyState', function () { return this.nodeType === 9 ? 'complete' : isMedia(this) ? (this.__ms ? this.__rs || 0 : this.__playing ? 4 : 0) : undefined; });
g.Audio = function (src) { const a = doc.createElement('audio'); if (src !== undefined) a.setAttribute('src', String(src)); return a; };
// No DRM: requestMediaKeySystemAccess refuses, so players fall back to clear streams (or say they cannot play).
g.navigator.requestMediaKeySystemAccess = () => Promise.reject(new g.DOMException('Unsupported keySystem or supportedConfigurations.', 'NotSupportedError'));
g.navigator.mediaCapabilities = {
  decodingInfo(c) {
    const v = c && c.video, a = c && c.audio;
    const ok = (!v || typeOk(v.contentType + (v.width ? ';width=' + v.width : '') + (v.height ? ';height=' + v.height : '') + (v.framerate ? ';framerate=' + v.framerate : ''), c.type === 'media-source')) &&
               (!a || typeOk(a.contentType, c.type === 'media-source'));
    const small = !v || (v.width || 0) * (v.height || 0) <= 640 * 360;
    return Promise.resolve({ supported: ok, smooth: ok && small, powerEfficient: false });
  },
  encodingInfo() { return Promise.resolve({ supported: false, smooth: false, powerEfficient: false }); },
};
def(P, 'isContentEditable', () => false);
def(P, 'sheet', () => null);
def(P, 'validity', () => ({ valid: true }));
def(P, 'labels', () => []);
def(P, 'assignedSlot', () => null);
def(P, 'part', function () { return new DOMTokenList(this); });
def(P, 'baseURI', () => W.url);
def(P, 'fonts', () => ({ ready: Promise.resolve(), status: 'loaded', load: () => Promise.resolve([]), check: () => true, add() {}, addEventListener() {}, removeEventListener() {}, forEach() {} }));
def(P, 'styleSheets', () => []);
def(P, 'adoptedStyleSheets', () => [], () => {});
// Fullscreen API: the element is drawn over everything, filling the viewport, and
// the browser makes its window fill the screen (it watches web_page_fullscreen()).
let fsEl = null;
const fsStyle = () => {
  let s = doc.getElementById('__weave_fs');
  if (!s) { s = doc.createElement('style'); s.id = '__weave_fs'; (doc.head || doc.documentElement).appendChild(s); }
  s.textContent = '[weave-fullscreen]{position:fixed!important;top:0!important;left:0!important;right:0!important;bottom:0!important;width:100%!important;height:100%!important;' +
    'max-width:none!important;max-height:none!important;margin:0!important;z-index:2147483647!important;background:#000!important;box-sizing:border-box!important}' +
    '[weave-fullscreen] video{object-fit:contain}';
};
const FS_INLINE = 'position:fixed;top:0;left:0;right:0;bottom:0;width:100%;height:100%;max-width:none;max-height:none;margin:0;z-index:2147483647;background:#000;box-sizing:border-box';
const fsUnstyle = el => {
  N.removeAttribute.call(el, 'weave-fullscreen');
  if (el.__fsSaved !== undefined) { if (el.__fsSaved === null) N.removeAttribute.call(el, 'style'); else N.setAttribute.call(el, 'style', el.__fsSaved); el.__fsSaved = undefined; }
};
const fsChange = el => { for (const t of [el, doc]) { if (!t) continue; const e = new Event('fullscreenchange', { bubbles: true }); e.target = el || doc; fire(t, e); const e2 = new Event('webkitfullscreenchange', { bubbles: true }); e2.target = el || doc; fire(t, e2); } };
P.requestFullscreen = P.webkitRequestFullscreen = P.webkitRequestFullScreen = function () {
  if (this.nodeType !== 1) return Promise.reject(new TypeError('not an element'));
  if (!(gesture || activated)) return Promise.reject(new g.DOMException('Permissions check failed', 'NotAllowedError'));
  if (fsEl && fsEl !== this) fsUnstyle(fsEl);
  fsEl = this; fsStyle(); N.setAttribute.call(this, 'weave-fullscreen', '');
  if (this.__fsSaved === undefined) {                 // drawn over everything, filling the viewport (inline: no stylesheet needed)
    this.__fsSaved = this.getAttribute('style');
    N.setAttribute.call(this, 'style', (this.__fsSaved ? this.__fsSaved + ';' : '') + FS_INLINE);
  }
  W.fullscreen(true);
  g.setTimeout(() => { g.innerWidth = W.width; fsChange(this); g.dispatchEvent(new Event('resize')); }, 0);
  return Promise.resolve();
};
P.webkitEnterFullscreen = P.webkitEnterFullScreen = P.requestFullscreen;
const leaveFs = () => {
  const el = fsEl; if (!el) return Promise.resolve();
  fsEl = null; fsUnstyle(el);
  W.fullscreen(false);
  g.setTimeout(() => { fsChange(el); g.dispatchEvent(new Event('resize')); }, 0);
  return Promise.resolve();
};
P.exitFullscreen = P.webkitExitFullscreen = P.webkitCancelFullScreen = P.webkitExitFullScreen = function () { return leaveFs(); };
W.leaveFullscreen = () => { leaveFs(); };
def(P, 'fullscreenElement', function () { return this.nodeType === 9 ? fsEl : null; });
def(P, 'webkitFullscreenElement', function () { return this.nodeType === 9 ? fsEl : null; });
def(P, 'webkitCurrentFullScreenElement', function () { return this.nodeType === 9 ? fsEl : null; });
def(P, 'fullscreenEnabled', () => true); def(P, 'webkitFullscreenEnabled', () => true);
def(P, 'fullscreen', function () { return this.nodeType === 9 && !!fsEl; }); def(P, 'webkitIsFullScreen', function () { return this.nodeType === 9 && !!fsEl; });
def(P, 'scrollingElement', () => doc.documentElement);
def(P, 'hidden', function () { return this.nodeType === 9 ? false : this.nodeType === 1 && this.hasAttribute('hidden'); },
  function (v) { if (this.nodeType === 1) v ? this.setAttribute('hidden', '') : this.removeAttribute('hidden'); });
const impl = { createHTMLDocument() { return fakeDoc(); }, createDocument() { return fakeDoc(); }, hasFeature: () => true,
  createDocumentType: () => null };
function fakeDoc() {
  const d = rawCreate.call(doc, 'html'), h = rawCreate.call(doc, 'head'), b = rawCreate.call(doc, 'body');
  N.appendChild.call(d, h); N.appendChild.call(d, b);
  return { nodeType: 9, nodeName: '#document', documentElement: d, head: h, body: b, defaultView: null, implementation: impl,
    createElement: n => doc.createElement(n), createElementNS: (ns, n) => doc.createElement(n), createTextNode: t => doc.createTextNode(t),
    createComment: t => doc.createComment(t), createDocumentFragment: () => doc.createDocumentFragment(),
    createTreeWalker: (r, s, f) => doc.createTreeWalker(r, s, f), createRange: () => doc.createRange(),
    importNode: (n, deep) => n.cloneNode(deep), adoptNode: n => n,
    querySelector: s => d.querySelector(s), querySelectorAll: s => d.querySelectorAll(s),
    getElementById: id => d.querySelector('#' + g.CSS.escape(String(id))), getElementsByTagName: t => d.querySelectorAll(t),
    addEventListener() {}, removeEventListener() {}, open() {}, close() {}, write(s) { b.insertAdjacentHTML('beforeend', String(s)); },
    get title() { const t = d.querySelector('title'); return t ? t.textContent : ''; } };
}
def(P, 'implementation', () => impl);
def(P, 'domain', () => loc.hostname, () => {});
def(P, 'lastModified', () => new Date().toLocaleString());
def(P, 'parentWindow', () => g);
def(P, 'contentWindow', () => null);
def(P, 'contentDocument', () => null);
// DOMParser: the markup is parsed into a detached tree that answers the usual
// document questions (there is one real document per page).
g.DOMParser = class DOMParser { parseFromString(s) { const d = fakeDoc(); d.body.innerHTML = String(s); return d; } };
g.XMLSerializer = class XMLSerializer { serializeToString(n) { return n.outerHTML ?? n.textContent ?? ''; } };
if (!g.DOMException) g.DOMException = class DOMException extends Error { constructor(m, n) { super(m); Object.defineProperty(this, 'name', { value: n || 'Error', configurable: true, writable: true }); Object.defineProperty(this, 'code', { value: 0, configurable: true, writable: true }); } };
g.DOMRect = g.DOMRectReadOnly = class DOMRect {
  constructor(x = 0, y = 0, w = 0, h = 0) { this.x = x; this.y = y; this.width = w; this.height = h; this.left = x; this.top = y; this.right = x + w; this.bottom = y + h; }
};
g.Blob = class Blob {
  constructor(parts = [], o = {}) {
    const chunks = [];
    for (const p of parts || []) chunks.push(typeof p === 'string' ? utf8(p) : u8of(p) || (p instanceof Blob ? p._b : utf8(String(p))));
    let n = 0; for (const c of chunks) n += c.byteLength;
    const b = new Uint8Array(n); let at = 0; for (const c of chunks) { b.set(c, at); at += c.byteLength; }
    this._b = b; this.size = n; this.type = o && o.type ? String(o.type).toLowerCase() : '';
  }
  get _t() { return unutf8(this._b); }
  text() { return Promise.resolve(unutf8(this._b)); }
  arrayBuffer() { return Promise.resolve(this._b.slice().buffer); }
  bytes() { return Promise.resolve(this._b.slice()); }
  slice(a, b, t) { return new g.Blob([this._b.slice(a, b)], { type: t || '' }); }
  stream() { return streamOf({ _b: this._b, bodyUsed: false }); }
};
g.File = class File extends g.Blob { constructor(parts, name, o) { super(parts, o); this.name = String(name); this.lastModified = (o && o.lastModified) || Date.now(); this.webkitRelativePath = ''; } };
const b64 = u => { let s = ''; for (let i = 0; i < u.length; i += 8192) s += String.fromCharCode.apply(null, u.subarray(i, i + 8192)); return g.btoa(s); };
g.FileReader = class FileReader {
  constructor() { this.result = null; this.readyState = 0; this.error = null; this._l = {}; }
  _done(v) {
    this.readyState = 1;
    g.setTimeout(() => {
      this.result = v; this.readyState = 2;
      for (const t of ['load', 'loadend']) {
        const e = new g.ProgressEvent(t, { lengthComputable: true, loaded: 1, total: 1 }); e.target = this;
        if (typeof this['on' + t] === 'function') guard(this['on' + t], this, e);
        for (const f of (this._l[t] || []).slice()) guard(f, this, e);
      }
    }, 0);
  }
  readAsText(b) { this._done(unutf8(b._b)); }
  readAsDataURL(b) { this._done('data:' + (b.type || 'application/octet-stream') + ';base64,' + b64(b._b)); }
  readAsArrayBuffer(b) { this._done(b._b.slice().buffer); }
  readAsBinaryString(b) { let s = ''; for (const c of b._b) s += String.fromCharCode(c); this._done(s); }
  abort() {} addEventListener(t, f) { (this._l[t] = this._l[t] || []).push(f); } removeEventListener(t, f) { const a = this._l[t]; if (a) { const i = a.indexOf(f); if (i >= 0) a.splice(i, 1); } }
};
// blob: addresses for Blobs and MediaSources (URL.createObjectURL)
const objUrls = new Map();
URL.createObjectURL = o => { const u = 'blob:' + (g.origin && g.origin !== 'null' ? g.origin : 'null') + '/' + g.crypto.randomUUID(); objUrls.set(u, o); return u; };
URL.revokeObjectURL = u => { objUrls.delete(String(u)); };
g.FormData = class FormData {
  constructor(form) {
    this._p = [];
    if (form && form.querySelectorAll) for (const el of form.querySelectorAll('input,select,textarea')) {
      const n = el.getAttribute('name'), t = (el.getAttribute('type') || '').toLowerCase();
      if (!n || el.hasAttribute('disabled') || ((t === 'checkbox' || t === 'radio') && !el.hasAttribute('checked')) || t === 'submit' || t === 'button' || t === 'file') continue;
      this._p.push([n, String(el.value ?? '')]);
    }
  }
  append(k, v) { this._p.push([String(k), typeof v === 'string' ? v : v && v._t !== undefined ? v._t : String(v)]); }
  set(k, v) { this.delete(k); this.append(k, v); } delete(k) { this._p = this._p.filter(x => x[0] !== k); }
  get(k) { const e = this._p.find(x => x[0] === k); return e ? e[1] : null; } getAll(k) { return this._p.filter(x => x[0] === k).map(x => x[1]); }
  has(k) { return this._p.some(x => x[0] === k); } forEach(fn) { this._p.forEach(([k, v]) => fn(v, k, this)); }
  entries() { return this._p[Symbol.iterator](); } keys() { return this._p.map(x => x[0])[Symbol.iterator](); } values() { return this._p.map(x => x[1])[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  toString() { return this._p.map(([k, v]) => encodeURIComponent(k) + '=' + encodeURIComponent(v)).join('&'); }
};
g.AbortSignal = class AbortSignal {
  constructor() { this.aborted = false; this.reason = undefined; this.onabort = null; }
  throwIfAborted() { if (this.aborted) throw this.reason; }
  _abort(r) { if (this.aborted) return; this.aborted = true; this.reason = r === undefined ? new g.DOMException('signal is aborted without reason', 'AbortError') : r; const e = new Event('abort'); e.target = this; fire(this, e); }
  static timeout(ms) { const s = new g.AbortSignal(); g.setTimeout(() => s._abort(new g.DOMException('signal timed out', 'TimeoutError')), ms | 0); return s; }
  static abort(r) { const s = new g.AbortSignal(); s._abort(r); return s; }
  static any(list) { const s = new g.AbortSignal(); for (const x of list || []) { if (x.aborted) { s._abort(x.reason); break; } x.addEventListener('abort', () => s._abort(x.reason)); } return s; }
};
Object.assign(g.AbortSignal.prototype, { addEventListener: addL, removeEventListener: remL, dispatchEvent(e) { e.target = this; fire(this, e); return true; } });
g.AbortController = class AbortController { constructor() { this.signal = new g.AbortSignal(); } abort(r) { this.signal._abort(r); } };
g.CSSStyleSheet = class CSSStyleSheet { constructor() { this.cssRules = []; } replaceSync() {} replace() { return Promise.resolve(this); } insertRule() { return 0; } deleteRule() {} };
g.Notification = class Notification { static requestPermission() { return Promise.resolve('denied'); } };
g.Notification.permission = 'denied';
g.Option = function (text, value) { const o = doc.createElement('option'); if (text !== undefined) o.textContent = String(text); if (value !== undefined) o.setAttribute('value', String(value)); return o; };
g.visualViewport = { width: W.width, height: W.height, scale: 1, offsetTop: 0, offsetLeft: 0, pageTop: 0, pageLeft: 0, addEventListener() {}, removeEventListener() {} };
g.indexedDB = { open() { const r = {}; g.setTimeout(() => { if (r.onerror) guard(r.onerror, r, new Event('error')); }, 0); return r; }, deleteDatabase() { return {}; } };
g.caches = { open: () => Promise.reject(new Error('no cache storage')), keys: () => Promise.resolve([]), match: () => Promise.resolve(undefined), has: () => Promise.resolve(false), delete: () => Promise.resolve(false) };
g.isSecureContext = W.url.startsWith('https:');
g.origin = (() => { try { const p = parseURL(W.url); return p.protocol + '//' + p.host; } catch (e) { return 'null'; } })();
g.name = ''; g.status = ''; g.closed = false; g.opener = null; g.frameElement = null;
g.clientInformation = g.navigator;
g.navigator.serviceWorker = { register: () => Promise.reject(new Error('not supported')), getRegistration: () => Promise.resolve(undefined), getRegistrations: () => Promise.resolve([]),
  ready: new Promise(() => {}), controller: null, addEventListener() {}, removeEventListener() {} };
g.navigator.connection = { effectiveType: '4g', saveData: false, downlink: 10, rtt: 50, addEventListener() {}, removeEventListener() {} };
g.navigator.deviceMemory = 4; g.navigator.pdfViewerEnabled = false;
g.navigator.mediaDevices = { enumerateDevices: () => Promise.resolve([]), getUserMedia: () => Promise.reject(new Error('not supported')) };
g.navigator.locks = { request: (n, a, b) => Promise.resolve().then(() => (typeof a === 'function' ? a : b)({ name: n })) };
// Names scripts test with "instanceof" or "typeof" and nothing more.
for (const n of ['SVGSVGElement', 'SVGGraphicsElement', 'SVGPathElement', 'SVGAnimatedString', 'SVGUseElement', 'SVGStyleElement',
  'NodeList', 'HTMLCollection', 'NamedNodeMap', 'Attr', 'Range', 'Selection', 'StaticRange', 'CSSStyleDeclaration', 'CSSRule',
  'CSSStyleRule', 'CSSMediaRule', 'StyleSheet', 'MediaQueryList', 'Location', 'History', 'Navigator', 'Screen',
  'DOMImplementation', 'ElementInternals', 'CustomElementRegistry', 'XPathResult', 'XMLDocument',
  'IntersectionObserverEntry', 'ResizeObserverEntry', 'MutationRecord', 'DataTransfer', 'ClipboardItem', 'Touch', 'TouchList',
  'ReadableStream', 'WritableStream', 'TransformStream', 'CompressionStream', 'DecompressionStream', 'MediaSource', 'MediaStream',
  'ImageData', 'ImageBitmap', 'OffscreenCanvas', 'CanvasRenderingContext2D', 'WebGLRenderingContext', 'Path2D', 'FontFace',
  'IDBKeyRange', 'HTMLUnknownElement', 'HTMLPictureElement', 'HTMLSourceElement', 'HTMLTrackElement', 'HTMLObjectElement',
  'HTMLEmbedElement', 'HTMLFieldSetElement', 'HTMLLegendElement', 'HTMLOptGroupElement', 'HTMLOutputElement', 'HTMLProgressElement',
  'HTMLMeterElement', 'HTMLDataListElement', 'HTMLTableRowElement', 'HTMLTableCellElement', 'HTMLTableSectionElement',
  'HTMLBRElement', 'HTMLHRElement', 'HTMLQuoteElement', 'HTMLTitleElement', 'HTMLBaseElement', 'HTMLAreaElement', 'HTMLMapElement',
  'HTMLTimeElement', 'HTMLDataElement', 'HTMLMenuElement', 'HTMLDListElement', 'HTMLModElement', 'HTMLFontElement',
  'ClipboardEvent', 'DragEvent', 'CompositionEvent', 'BeforeUnloadEvent', 'PromiseRejectionEvent', 'ToggleEvent', 'CloseEvent',
  'SecurityPolicyViolationEvent', 'MediaQueryListEvent', 'GamepadEvent', 'DeviceOrientationEvent', 'FormDataEvent'])
  if (!(n in g)) g[n] = n.endsWith('Event') ? class extends Event { constructor(t, o = {}) { super(t, o); Object.assign(this, o); } }
    : n.startsWith('HTML') || n.startsWith('SVG') ? ctor(n, () => false) : (() => { const C = function () {}; Object.defineProperty(C, 'name', { value: n }); return C; })();
const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
g.atob = s => { let o = '', b = 0, n = 0; for (const c of String(s).replace(/[^A-Za-z0-9+\/]/g, '')) { b = (b << 6) | B64.indexOf(c); n += 6; if (n >= 8) { n -= 8; o += String.fromCharCode((b >> n) & 255); } } return o; };
g.btoa = s => { s = String(s); let o = ''; for (let i = 0; i < s.length; i += 3) { const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2); const t = (a << 16) | ((b || 0) << 8) | (c || 0); o += B64[t >> 18 & 63] + B64[t >> 12 & 63] + (i + 1 < s.length ? B64[t >> 6 & 63] : '=') + (i + 2 < s.length ? B64[t & 63] : '='); } return o; };
g.TextEncoder = class TextEncoder { get encoding() { return 'utf-8'; } encode(s) { return W.utf8Encode(s === undefined ? '' : String(s)); } encodeInto(s, a) { const b = W.utf8Encode(String(s)); const n = Math.min(b.length, a.length); a.set(b.subarray(0, n)); return { read: String(s).length, written: n }; } };
g.TextDecoder = class TextDecoder {
  constructor(label) { this._l = String(label || 'utf-8').toLowerCase(); this.fatal = false; this.ignoreBOM = false; }
  get encoding() { return /^(utf-?8|unicode-1-1-utf-8)$/.test(this._l) ? 'utf-8' : this._l; }
  decode(a) {
    if (a == null) return '';
    const u = u8of(a); if (!u) return '';
    if (/^(utf-?16(le)?)$/.test(this._l)) { let s = ''; for (let i = 0; i + 1 < u.length; i += 2) s += String.fromCharCode(u[i] | u[i + 1] << 8); return s; }
    if (/latin|ascii|iso-8859|windows-125/.test(this._l)) { let s = ''; for (let i = 0; i < u.length; i += 8192) s += String.fromCharCode.apply(null, u.subarray(i, i + 8192)); return s; }
    return W.utf8Decode(u);
  }
};
g.getSelection = () => ({ rangeCount: 0, removeAllRanges() {}, addRange() {}, toString() { return ''; } });
if (!g.Intl) g.Intl = {
  DateTimeFormat: class { format(d) { return new Date(d).toLocaleString(); } formatToParts() { return []; } resolvedOptions() { return { timeZone: 'UTC', locale: 'en-US' }; } },
  NumberFormat: class { format(n) { return String(n); } resolvedOptions() { return { locale: 'en-US' }; } },
  PluralRules: class { select(n) { return n === 1 ? 'one' : 'other'; } },
  Collator: class { compare(a, b) { return a < b ? -1 : a > b ? 1 : 0; } },
  RelativeTimeFormat: class { format(v, u) { return v + ' ' + u; } },
};
for (const k of ['DateTimeFormat', 'NumberFormat', 'PluralRules', 'Collator', 'RelativeTimeFormat', 'ListFormat', 'DisplayNames', 'Segmenter', 'Locale'])
  if (typeof g.Intl[k] === 'function' && !g.Intl[k].supportedLocalesOf) try { g.Intl[k].supportedLocalesOf = l => (Array.isArray(l) ? l : l ? [l] : []).map(String); } catch (e) {}
if (!g.Intl.getCanonicalLocales) g.Intl.getCanonicalLocales = l => (Array.isArray(l) ? l : l ? [l] : []).map(String);
// A getter with no setter on the shared node prototype must not make an assignment throw: a
// component's own property of the same name (Polymer sets 'labels', 'part', ...) lands on the element.
for (const k of Object.getOwnPropertyNames(P)) {
  const d = Object.getOwnPropertyDescriptor(P, k);
  if (d && d.get && !d.set && d.configurable)
    Object.defineProperty(P, k, { get: d.get, set(v) { Object.defineProperty(this, k, { value: v, writable: true, configurable: true, enumerable: true }); }, configurable: true, enumerable: d.enumerable });
}
})();
