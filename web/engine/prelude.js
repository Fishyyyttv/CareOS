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
ctor('ShadowRoot', () => false);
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
  if (t) return t;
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
P.attachShadow = function (o) {
  const r = rawCreate.call(doc, 'weave-shadow');
  r.host = this; r.mode = (o && o.mode) || 'open';
  this.__shadow = r;
  return r;
};
P.animate = function () { return { finished: Promise.resolve(), cancel() {}, play() {}, pause() {}, finish() {} }; };
P.isEqualNode = P.isSameNode = function (o) { return o === this; };
P.compareDocumentPosition = function (o) { return this.contains(o) ? 20 : (o && o.contains && o.contains(this)) ? 10 : 4; };
P.createEvent = function () { return new Event(''); };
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
class CustomEvent extends Event { constructor(t, o = {}) { super(t, o); this.detail = o.detail ?? null; } }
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
  gesture = type === 'click' || type === 'keydown';   // audio may start only from these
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
g.getComputedStyle = el => {
  const o = el && el._computed ? el._computed() : {};
  o.getPropertyValue = n => o[String(n).replace(/-([a-z])/g, (_, c) => c.toUpperCase())] || '';
  return o;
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
// fetch() and XMLHttpRequest: GET, and other methods with a text body,
// no CORS checks (a thin native client), trackers refused by the engine's blocklist.
const toBytes = s => { const a = new Uint8Array(s.length); for (let i = 0; i < s.length; i++) a[i] = s.charCodeAt(i) & 255; return a; };
const hdrOf = (h, k) => { if (!h) return ''; if (typeof h.get === 'function') return h.get(k) || ''; for (const n of Object.keys(h)) if (n.toLowerCase() === k) return String(h[n]); return ''; };
const bodyText = b => b == null ? '' : (typeof b === 'string' ? b : (typeof g.URLSearchParams === 'function' && b instanceof g.URLSearchParams) ? b.toString() : String(b));
const netGet = (method, url, body, type) => {
  const m = String(method || 'GET').toUpperCase();
  if (m === 'GET' || m === 'HEAD') return W.fetchText(String(url));
  return W.fetchText(String(url), m, bodyText(body), type || (typeof g.URLSearchParams === 'function' && body instanceof g.URLSearchParams ? 'application/x-www-form-urlencoded' : ''));
};
g.Headers = class {
  constructor(init) { this.m = {}; if (init) for (const k of Object.keys(init)) this.m[k.toLowerCase()] = String(init[k]); }
  get(k) { const v = this.m[String(k).toLowerCase()]; return v === undefined ? null : v; }
  has(k) { return String(k).toLowerCase() in this.m; }
  set(k, v) { this.m[String(k).toLowerCase()] = String(v); } append(k, v) { this.set(k, v); } delete(k) { delete this.m[String(k).toLowerCase()]; }
  forEach(f) { for (const k of Object.keys(this.m)) f(this.m[k], k, this); }
};
g.Response = class {
  constructor(body, init) {
    init = init || {}; this._body = body == null ? '' : String(body);
    this.status = init.status === undefined ? 200 : init.status; this.ok = this.status >= 200 && this.status < 300;
    this.statusText = init.statusText || (this.ok ? 'OK' : ''); this.headers = new g.Headers(init.headers); this.url = init.url || ''; this.bodyUsed = false; this.type = 'basic';
  }
  text() { this.bodyUsed = true; return Promise.resolve(this._body); }
  json() { this.bodyUsed = true; try { return Promise.resolve(JSON.parse(this._body)); } catch (e) { return Promise.reject(e); } }
  arrayBuffer() { this.bodyUsed = true; return Promise.resolve(toBytes(this._body).buffer); }
  blob() { return this.text(); }
  clone() { return new g.Response(this._body, { status: this.status, statusText: this.statusText, url: this.url }); }
};
g.Request = class { constructor(u, o) { o = o || {}; this.url = typeof u === 'string' ? u : (u && u.url) || String(u); this.method = o.method || (u && u.method) || 'GET'; this.headers = new g.Headers(o.headers); } };
g.fetch = (input, opts) => {
  const url = typeof input === 'string' ? input : (input && input.url) || String(input);
  const method = (opts && opts.method) || (input && input.method) || 'GET';
  return new Promise((resolve, reject) => {
    g.setTimeout(() => {
      const body = netGet(method, url, (opts && opts.body), hdrOf((opts && opts.headers) || (input && input.headers), 'content-type'));
      if (body === null) reject(new TypeError('Failed to fetch'));
      else resolve(new g.Response(body, { status: 200, url: new URL(url, g.location.href).href, headers: { 'content-type': /^\s*[\[{]/.test(body) ? 'application/json' : 'text/html' } }));
    }, 0);
  });
};
g.XMLHttpRequest = class {
  constructor() { this.readyState = 0; this.status = 0; this.statusText = ''; this.responseText = ''; this.response = ''; this.responseType = ''; this.responseURL = ''; this.timeout = 0; this.withCredentials = false; this._l = {}; this._h = {}; }
  open(method, url) { this._m = method; this._u = url; this.readyState = 1; this._fire('readystatechange'); }
  _on(t, f) { (this._l[t] = this._l[t] || []).push(f); }
  addEventListener(t, f) { this._on(t, f); } removeEventListener(t, f) { const a = this._l[t]; if (a) { const i = a.indexOf(f); if (i >= 0) a.splice(i, 1); } }
  _fire(t) { const e = new Event(t); try { if (typeof this['on' + t] === 'function') this['on' + t](e); } catch (x) {} for (const f of (this._l[t] || []).slice()) { try { f.call(this, e); } catch (x) {} } }
  send(data) {
    g.setTimeout(() => {
      if (this._abort) return;
      const body = netGet(this._m, this._u, data, hdrOf(this._h, 'content-type'));
      this.readyState = 2; this._fire('readystatechange');
      this.readyState = 3; this._fire('readystatechange');
      if (body === null) { this.status = 0; this.readyState = 4; this._fire('readystatechange'); this._fire('error'); this._fire('loadend'); return; }
      this.status = 200; this.statusText = 'OK'; this.responseURL = new URL(this._u, g.location.href).href; this.responseText = body;
      if (this.responseType === 'json') { try { this.response = JSON.parse(body); } catch (e) { this.response = null; } }
      else if (this.responseType === 'arraybuffer') this.response = toBytes(body).buffer;
      else this.response = body;
      this.readyState = 4; this._fire('readystatechange'); this._fire('load'); this._fire('loadend');
    }, 0);
  }
  setRequestHeader(k, v) { this._h[k] = v; } abort() { this._abort = true; this._fire('abort'); }
  getAllResponseHeaders() { return ''; } getResponseHeader(k) { return /^content-type$/i.test(k) ? 'text/html' : null; } overrideMimeType() {}
};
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
// Vorbis; H.264, VP8, VP9, Theora), and only when the user clicked or typed --
// except a muted video, which may start by itself as in other browsers.
P.canPlayType = t => { t = String(t); return /av01|hvc1|hev1|mpegurl|dash/i.test(t) ? '' : /wav|flac|mpeg|mp3|mp4|aac|ogg|opus|vorbis|webm|vp8|vp9|avc1|theora/i.test(t) ? 'maybe' : ''; };
P.play = function () {
  const video = this.localName === 'video';
  let srcEl = this.getAttribute('src') ? this : null;
  if (!srcEl && this.querySelectorAll) {
    for (const s of this.querySelectorAll('source[src]')) { if (!s.type || this.canPlayType(s.type)) { srcEl = s; break; } }
  }
  const src = srcEl ? srcEl.src : '';
  const muted = video && (this.muted || this.hasAttribute('muted'));
  if ((this.localName === 'audio' || video) && src && (gesture || muted) && W.mediaPlay(src, this, video ? (muted ? 3 : 2) : 1)) {
    this.__playing = true;
    g.setTimeout(() => { this.dispatchEvent(new Event('play')); this.dispatchEvent(new Event('playing')); }, 0);
    return Promise.resolve();
  }
  return Promise.reject(new g.DOMException('The element has no supported sources.', 'NotSupportedError'));
};
P.pause = function () { if (this.__playing) { this.__playing = false; W.mediaStop(); this.dispatchEvent(new Event('pause')); } };
P.load = function () {};
def(P, 'paused', function () { const s = W.mediaState(this); return s ? s[2] : !this.__playing; });
def(P, 'currentTime', function () { const s = W.mediaState(this); return s ? s[0] : 0; }, () => {});
def(P, 'duration', function () { const s = W.mediaState(this); return s ? s[1] : NaN; });
def(P, 'volume', () => 1, () => {});
def(P, 'muted', function () { return !!this.__muted || this.hasAttribute && this.hasAttribute('muted'); }, function (v) { this.__muted = !!v; });
def(P, 'readyState', function () { return this.nodeType === 9 ? 'complete' : 0; });
g.Audio = function (src) { const a = doc.createElement('audio'); if (src !== undefined) a.setAttribute('src', String(src)); return a; };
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
def(P, 'fullscreenElement', () => null);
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
  constructor(parts = [], o = {}) { this._t = parts.map(p => typeof p === 'string' ? p : p && p._t !== undefined ? p._t : String(p)).join(''); this.size = this._t.length; this.type = o.type || ''; }
  text() { return Promise.resolve(this._t); } arrayBuffer() { return Promise.resolve(toBytes(this._t).buffer); }
  slice(a, b, t) { return new g.Blob([this._t.slice(a, b)], { type: t || this.type }); }
};
g.File = class File extends g.Blob { constructor(parts, name, o) { super(parts, o); this.name = String(name); this.lastModified = Date.now(); } };
g.FileReader = class FileReader {
  constructor() { this.result = null; this.readyState = 0; }
  _done(v) { g.setTimeout(() => { this.result = v; this.readyState = 2; const e = new Event('load'); e.target = this; if (this.onload) guard(this.onload, this, e); if (this.onloadend) guard(this.onloadend, this, e); }, 0); }
  readAsText(b) { this._done(b._t ?? ''); } readAsDataURL(b) { this._done('data:' + (b.type || '') + ';base64,' + g.btoa(b._t ?? '')); }
  readAsArrayBuffer(b) { this._done(toBytes(b._t ?? '').buffer); } abort() {} addEventListener(t, f) { this['on' + t] = f; }
};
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
g.AbortSignal = class AbortSignal { constructor() { this.aborted = false; this.reason = undefined; } addEventListener() {} removeEventListener() {} throwIfAborted() {}
  static timeout() { return new g.AbortSignal(); } static abort() { const s = new g.AbortSignal(); s.aborted = true; return s; } static any() { return new g.AbortSignal(); } };
g.AbortController = class AbortController { constructor() { this.signal = new g.AbortSignal(); } abort(r) { this.signal.aborted = true; this.signal.reason = r; } };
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
  'CSSStyleRule', 'CSSMediaRule', 'StyleSheet', 'MediaQueryList', 'Window', 'Location', 'History', 'Navigator', 'Screen',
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
g.TextEncoder = class { encode(s) { return new Uint8Array(unescape(encodeURIComponent(String(s))).split('').map(c => c.charCodeAt(0))); } };
g.TextDecoder = class { decode(a) { try { a = a || []; let s = ''; for (let i = 0; i < a.length; i += 8192) s += String.fromCharCode.apply(null, Array.prototype.slice.call(a, i, i + 8192)); return decodeURIComponent(escape(s)); } catch (e) { return ''; } } };   // chunked: spreading a large buffer overflows the stack
g.getSelection = () => ({ rangeCount: 0, removeAllRanges() {}, addRange() {}, toString() { return ''; } });
if (!g.Intl) g.Intl = {
  DateTimeFormat: class { format(d) { return new Date(d).toLocaleString(); } formatToParts() { return []; } resolvedOptions() { return { timeZone: 'UTC', locale: 'en-US' }; } },
  NumberFormat: class { format(n) { return String(n); } resolvedOptions() { return { locale: 'en-US' }; } },
  PluralRules: class { select(n) { return n === 1 ? 'one' : 'other'; } },
  Collator: class { compare(a, b) { return a < b ? -1 : a > b ? 1 : 0; } },
  RelativeTimeFormat: class { format(v, u) { return v + ' ' + u; } },
};
})();
