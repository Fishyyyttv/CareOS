// web/engine/prelude.js -- browser API surface for Weave, layered on the C
// primitives in js.c (Node.prototype methods + the __weave host object).
// Regenerate js_prelude.h after editing: web/host/gen_prelude.sh
(function () {
'use strict';
const W = __weave, P = W.NodeProto, doc = W.document, g = globalThis;
g.window = g; g.self = g; g.top = g; g.parent = g; g.frames = g; g.document = doc;

const NODE = { ELEMENT_NODE: 1, ATTRIBUTE_NODE: 2, TEXT_NODE: 3, CDATA_SECTION_NODE: 4, ENTITY_REFERENCE_NODE: 5, ENTITY_NODE: 6,
  PROCESSING_INSTRUCTION_NODE: 7, COMMENT_NODE: 8, DOCUMENT_NODE: 9, DOCUMENT_TYPE_NODE: 10, DOCUMENT_FRAGMENT_NODE: 11, NOTATION_NODE: 12,
  DOCUMENT_POSITION_DISCONNECTED: 1, DOCUMENT_POSITION_PRECEDING: 2, DOCUMENT_POSITION_FOLLOWING: 4, DOCUMENT_POSITION_CONTAINS: 8,
  DOCUMENT_POSITION_CONTAINED_BY: 16, DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC: 32 };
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
for (const a of ['hidden', 'disabled', 'required', 'multiple', 'autofocus', 'defer', 'async', 'open'])
  boolProp(a, a);
boolProp('readOnly', 'readonly');
for (const a of ['href', 'src', 'action']) def(P, a, function () {
  const v = this.nodeType === 1 ? this.getAttribute(a) : null;
  if (v == null) return '';
  try { return new URL(v, W.url).href; } catch (e) { return v; }
}, function (v) { this.setAttribute(a, String(v)); });

// Each common element type has its own prototype under the shared one (HTMLInputElement.prototype
// -> HTMLElement.prototype), as in a browser: what only form controls have (value, checked, ...)
// lives there, so it neither shows on other elements nor catches a component's own property of the
// same name. The engine gives new wrappers of that tag the prototype (W.setTagProto).
const TAGP = Object.create(null);
const tagProto = (name, tags) => {
  const C = g[name] || ctor(name, x => isEl(x) && tags.includes(x.localName));
  const pr = Object.create(P);
  Object.defineProperty(pr, 'constructor', { value: C, writable: true, configurable: true });
  Object.defineProperty(pr, Symbol.toStringTag, { value: name, configurable: true });
  C.prototype = pr;
  for (const t of tags) { TAGP[t] = pr; W.setTagProto(doc.createElement(t), pr); }
  return pr;
};
const IN = tagProto('HTMLInputElement', ['input']), TA = tagProto('HTMLTextAreaElement', ['textarea']),
  SE = tagProto('HTMLSelectElement', ['select']), OP = tagProto('HTMLOptionElement', ['option']),
  BU = tagProto('HTMLButtonElement', ['button']), FO = tagProto('HTMLFormElement', ['form']),
  DI = tagProto('HTMLDialogElement', ['dialog']), SC = tagProto('HTMLScriptElement', ['script']),
  AN = tagProto('HTMLAnchorElement', ['a']), TI = tagProto('HTMLTitleElement', ['title']),
  OU = tagProto('HTMLOutputElement', ['output']), LI = tagProto('HTMLLIElement', ['li']),
  DA = tagProto('HTMLDataElement', ['data']), ME = tagProto('HTMLMeterElement', ['meter']),
  PR = tagProto('HTMLProgressElement', ['progress']), PA = tagProto('HTMLParamElement', ['param']);
for (const n of ['HTMLDivElement:div', 'HTMLSpanElement:span', 'HTMLImageElement:img', 'HTMLIFrameElement:iframe',
  'HTMLCanvasElement:canvas', 'HTMLTemplateElement:template', 'HTMLBodyElement:body', 'HTMLUListElement:ul',
  'HTMLTableElement:table', 'HTMLLinkElement:link', 'HTMLStyleElement:style', 'HTMLMetaElement:meta',
  'HTMLParagraphElement:p', 'HTMLLabelElement:label', 'HTMLDetailsElement:details', 'HTMLHtmlElement:html',
  'HTMLHeadElement:head', 'HTMLSlotElement:slot', 'HTMLPreElement:pre', 'HTMLOListElement:ol', 'HTMLSourceElement:source',
  'HTMLTableRowElement:tr', 'HTMLTableCellElement:td,th', 'HTMLTableSectionElement:thead,tbody,tfoot',
  'HTMLHeadingElement:h1,h2,h3,h4,h5,h6', 'HTMLBRElement:br', 'HTMLHRElement:hr', 'HTMLPictureElement:picture',
  'HTMLFieldSetElement:fieldset', 'HTMLLegendElement:legend', 'HTMLOptGroupElement:optgroup', 'HTMLBaseElement:base',
  'HTMLDListElement:dl', 'HTMLQuoteElement:blockquote,q', 'HTMLTimeElement:time', 'HTMLTrackElement:track',
  'HTMLEmbedElement:embed', 'HTMLObjectElement:object', 'HTMLMapElement:map', 'HTMLAreaElement:area',
  'HTMLDataListElement:datalist', 'HTMLMenuElement:menu', 'HTMLModElement:ins,del', 'HTMLTableCaptionElement:caption',
  'HTMLTableColElement:col,colgroup']) {
  const [name, tags] = n.split(':'); tagProto(name, tags.split(','));
}
// <video>/<audio> share HTMLMediaElement.prototype
{ const M = Object.create(P), MC = g.HTMLMediaElement;
  Object.defineProperty(M, 'constructor', { value: MC, writable: true, configurable: true }); MC.prototype = M;
  for (const [name, tag] of [['HTMLVideoElement', 'video'], ['HTMLAudioElement', 'audio']]) {
    const pr = Object.create(M), C = g[name];
    Object.defineProperty(pr, 'constructor', { value: C, writable: true, configurable: true });
    Object.defineProperty(pr, Symbol.toStringTag, { value: name, configurable: true });
    C.prototype = pr; TAGP[tag] = pr; W.setTagProto(doc.createElement(tag), pr);
  } }
const defOn = (protos, name, get, set) => { for (const o of protos) def(o, name, get, set); };
const boolOn = (protos, prop, attr) => defOn(protos, prop, function () { return this.hasAttribute(attr); },
  function (v) { v ? this.setAttribute(attr, '') : this.removeAttribute(attr); });

const optValue = o => o.getAttribute('value') ?? dText.get.call(o).replace(/\s+/g, ' ').trim();
defOn([IN, TA, SE, BU, OP, OU, LI, DA, ME, PR, PA], 'value', function () {
  const t = this.localName;
  if (t === 'textarea' && !this.hasAttribute('value')) return dText.get.call(this);
  if (t === 'select') {
    const o = this.querySelector('option[selected]') || (this.hasAttribute('multiple') ? null : this.querySelector('option'));
    return o ? optValue(o) : '';
  }
  if (t === 'option') return optValue(this);
  if (t === 'output') return dText.get.call(this);
  if (t === 'li' || t === 'meter' || t === 'progress') { const v = parseFloat(this.getAttribute('value')); return isNaN(v) ? 0 : v; }
  const v = this.getAttribute('value');
  if (t === 'input' && v == null) { const ty = (this.getAttribute('type') || '').toLowerCase(); return ty === 'checkbox' || ty === 'radio' ? 'on' : ''; }
  return v ?? '';
}, function (v) {
  const t = this.localName;
  v = v == null ? '' : String(v);
  if (t === 'select') {
    let found = false;
    for (const o of this.querySelectorAll('option')) {
      const match = !found && optValue(o) === v;
      o.selected = match; found ||= match;
    }
  } else if (t === 'output') dText.set.call(this, v);
  else this.setAttribute('value', v);
});
// The markup's value (the "value" attribute; a <textarea>'s text), and a checkbox's markup state.
defOn([IN, TA, OU], 'defaultValue', function () {
  return this.localName === 'input' ? (this.getAttribute('value') ?? '') : dText.get.call(this);
}, function (v) { if (this.localName === 'input') this.setAttribute('value', String(v)); else dText.set.call(this, String(v)); });
boolOn([IN], 'checked', 'checked'); boolOn([IN], 'defaultChecked', 'checked');
boolOn([OP], 'selected', 'selected'); boolOn([OP], 'defaultSelected', 'selected');
def(IN, 'indeterminate', function () { return !!this.__indet; }, function (v) { this.__indet = !!v; });
def(OP, 'index', function () { const s = this.closest('select'); return s ? [...s.querySelectorAll('option')].indexOf(this) : 0; });
def(OP, 'label', function () { return this.getAttribute('label') ?? dText.get.call(this).trim(); }, function (v) { this.setAttribute('label', String(v)); });
// <script>.text / <title>.text / <option>.text / <a>.text: the element's text
defOn([SC, TI, OP, AN], 'text', function () { return this.localName === 'option' ? dText.get.call(this).replace(/\s+/g, ' ').trim() : dText.get.call(this); },
  function (v) { dText.set.call(this, String(v)); });
def(P, 'tabIndex', function () {
  if (this.nodeType !== 1) return -1;
  const t = this.getAttribute('tabindex');
  if (t != null && /^-?\d+$/.test(t.trim())) return parseInt(t, 10);
  return /^(a|button|input|select|textarea|iframe|summary)$/.test(this.localName) || this.isContentEditable ? 0 : -1;
}, function (v) { this.setAttribute('tabindex', String(v | 0)); });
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
def(P, 'relList', function () { return /^(link|a|area|form)$/.test(this.localName) ? new DOMTokenList(this, 'rel') : undefined; });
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
def(P, 'clientHeight', function () { if (this.nodeType !== 1) return 0; if (this === doc.documentElement) return W.height; const i = W.scrollInfo(this); return i[5] || (rect(this).height | 0); });
def(P, 'offsetTop', function () { return (rect(this).top + g.scrollY) | 0; });
def(P, 'offsetLeft', function () { return rect(this).left | 0; });
def(P, 'offsetParent', function () { return this.parentElement; });
// Element scrolling (W.scrollInfo / W.setScroll); <html> and <body> scroll the page itself.
const rootScroller = el => el === doc.documentElement || el === doc.body;
const scrollEvt = el => g.setTimeout(() => { const e = new Event('scroll', { bubbles: false }); el.dispatchEvent(e); g.setTimeout(() => el.dispatchEvent(new Event('scrollend')), 0); }, 0);
def(P, 'scrollHeight', function () {
  if (this.nodeType !== 1) return 0;
  if (rootScroller(this)) return Math.max(W.docHeight ? W.docHeight() : 0, W.height, rect(this).height | 0);
  return W.scrollInfo(this)[3] || (rect(this).height | 0);
});
def(P, 'scrollWidth', function () { if (this.nodeType !== 1) return 0; return W.scrollInfo(this)[2] || (rect(this).width | 0); });
def(P, 'scrollTop', function () { if (this.nodeType !== 1) return 0; return rootScroller(this) ? W.pageScrollY() : W.scrollInfo(this)[1]; },
  function (v) {
    if (this.nodeType !== 1) return;
    v = +v || 0;
    if (rootScroller(this)) { W.scrollTo(0, v | 0); return; }
    const i = W.scrollInfo(this); if (W.setScroll(this, i[0], v)) scrollEvt(this);
  });
def(P, 'scrollLeft', function () { return this.nodeType === 1 && !rootScroller(this) ? W.scrollInfo(this)[0] : 0; },
  function (v) { if (this.nodeType !== 1 || rootScroller(this)) return; const i = W.scrollInfo(this); if (W.setScroll(this, +v || 0, i[1])) scrollEvt(this); });
const scrollArgs = (el, a, b, rel) => {
  let x, y;
  if (a && typeof a === 'object') { x = a.left; y = a.top; } else { x = a; y = b; }
  const i = W.scrollInfo(el);
  x = x === undefined || x === null ? (rel ? 0 : i[0]) : +x || 0; y = y === undefined || y === null ? (rel ? 0 : i[1]) : +y || 0;
  return rel ? [i[0] + x, i[1] + y] : [x, y];
};
P.scrollTo = P.scroll = function (a, b) {
  if (rootScroller(this)) { g.scrollTo(a, b); return; }
  const [x, y] = scrollArgs(this, a, b, false); if (W.setScroll(this, x, y)) scrollEvt(this);
};
P.scrollBy = function (a, b) {
  if (rootScroller(this)) { g.scrollBy(a, b); return; }
  const [x, y] = scrollArgs(this, a, b, true); if (W.setScroll(this, x, y)) scrollEvt(this);
};
// scrollIntoView: every scroll box around the element, then the page, bring it into view
P.scrollIntoView = function (o) {
  if (this.nodeType !== 1 || !this.isConnected) return;
  const block = (o && typeof o === 'object' && o.block) || (o === false ? 'end' : 'start');
  for (let a = this.parentElement; a && !rootScroller(a); a = a.parentElement) {
    const i = W.scrollInfo(a);
    if (i[3] <= i[5] + 1 && i[2] <= i[4] + 1) continue;
    const er = this.getBoundingClientRect(), ar = a.getBoundingClientRect();
    let dy = 0;
    if (block === 'center') dy = (er.top + er.height / 2) - (ar.top + ar.height / 2);
    else if (block === 'end') dy = er.bottom - ar.bottom;
    else if (block === 'nearest') dy = er.top < ar.top ? er.top - ar.top : er.bottom > ar.bottom ? er.bottom - ar.bottom : 0;
    else dy = er.top - ar.top;
    if (dy && W.setScroll(a, i[0], i[1] + dy)) scrollEvt(a);
  }
  const r = this.getBoundingClientRect(), py = W.pageScrollY();
  let ty = py + r.top;
  if (block === 'center') ty = py + r.top + r.height / 2 - W.height / 2;
  else if (block === 'end') ty = py + r.bottom - W.height;
  else if (block === 'nearest') ty = r.top < 0 ? py + r.top : r.bottom > W.height ? py + r.bottom - W.height : py;
  if ((ty | 0) !== py) W.scrollTo(0, Math.max(0, ty | 0));
};
P.scrollIntoViewIfNeeded = function () { this.scrollIntoView({ block: 'nearest' }); };
def(P, 'cookie', () => W.cookieGet(), v => { W.cookieSet(String(v)); });
def(P, 'defaultView', () => g);
// The focused element: what the engine's text focus or a script's el.focus() chose.
let focusedEl = null;
def(P, 'activeElement', () => (focusedEl && focusedEl.isConnected ? focusedEl : doc.body));
def(P, 'forms', function () { return this.querySelectorAll('form'); });
def(P, 'images', function () { return this.querySelectorAll('img'); });
// <img>: load / error events once the browser has fetched the picture (pages wait
// for them: YouTube shows a thumbnail only after its load event), complete,
// naturalWidth / naturalHeight.
const imgWait = new Set();
let imgTimer = 0;
const imgCheck = () => {
  const now = W.now();
  for (const el of imgWait) {
    const i = W.imgInfo(el);
    if (!i) { imgWait.delete(el); continue; }               // src removed
    if (i[0] === 1 || i[0] === 2 || (i[0] === -1 && now - el.__imgSince > 30000 && el.isConnected)) {
      imgWait.delete(el);
      const e = new Event(i[0] === 1 ? 'load' : 'error'); e.target = el; fire(el, e);
    }
  }
  if (!imgWait.size && imgTimer) { g.clearInterval(imgTimer); imgTimer = 0; }
};
const imgWatch = el => {
  el.__imgSince = W.now(); imgWait.add(el);
  if (!imgTimer) imgTimer = g.setInterval(imgCheck, 200);
};
def(P, 'complete', function () { if (this.localName !== 'img') return undefined; const i = W.imgInfo(this); return !i || i[0] === 1 || i[0] === 2; });
def(P, 'naturalWidth', function () { const i = this.localName === 'img' ? W.imgInfo(this) : null; return i && i[0] === 1 ? i[1] : 0; });
def(P, 'naturalHeight', function () { const i = this.localName === 'img' ? W.imgInfo(this) : null; return i && i[0] === 1 ? i[2] : 0; });
P.decode = function () { return new Promise((res, rej) => { if (this.complete) return res(); const ok = () => { this.removeEventListener('load', ok); res(); }; this.addEventListener('load', ok); this.addEventListener('error', () => rej(new g.DOMException('decode failed', 'EncodingError'))); }); };
// document.all: the legacy collection, an [[IsHTMLDDA]] object (falsy, typeof "undefined")
// as in every browser; scripts test "x !== document.all" to mean "x is not undefined".
let htmlAll = null;
def(P, 'all', function () {
  if (this.nodeType !== 9) return undefined;
  if (!htmlAll) { htmlAll = W.htmlAll(); Object.defineProperties(htmlAll, { length: { get: () => doc.querySelectorAll('*').length },
    item: { value: i => doc.querySelectorAll('*')[i | 0] ?? null }, namedItem: { value: n => doc.getElementById(String(n)) } }); }
  return htmlAll;
});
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
// moveBefore: insertBefore that keeps the node's state (here a plain move)
P.moveBefore = function (n, ref) { return this.insertBefore(n, ref === undefined ? null : ref); };
// setHTMLUnsafe / getHTML: innerHTML (no declarative shadow roots here)
P.setHTMLUnsafe = function (html) { this.innerHTML = String(html); };
P.getHTML = function () { return this.innerHTML; };
P.toggleAttribute = function (a, f) { const on = f === undefined ? !this.hasAttribute(a) : !!f; on ? this.setAttribute(a, '') : this.removeAttribute(a); return on; };
P.focus = P.blur = P.select = P.normalize = P.reset = function () {};
const focusEvt = (el, type, bubbles, rel) => { const e = new g.FocusEvent(type, { bubbles, cancelable: false, composed: true, relatedTarget: rel || null, view: g }); e.isTrusted = true; el.dispatchEvent(e); };
// :focus / :focus-within / :focus-visible are engine attributes (set natively: no mutation records)
let kbModality = false;
const focusState = (el, on) => {
  if (!el || el.nodeType !== 1) return;
  const st = (e, a) => { try { on ? N.setAttribute.call(e, a, '') : N.removeAttribute.call(e, a); } catch (x) {} };
  st(el, 'weave-focus');
  const t = el.localName, ty = (el.getAttribute('type') || '').toLowerCase();
  const textish = t === 'textarea' || (t === 'input' && !/^(button|submit|reset|checkbox|radio|range|color|file|image)$/.test(ty)) || el.isContentEditable;
  if (!on || textish || kbModality) st(el, 'weave-focus-visible');
  for (let a = el; a && a.nodeType === 1; a = a.parentNode) st(a, 'weave-focus-within');
};
const focusMove = n => {
  const old = focusedEl && focusedEl.isConnected ? focusedEl : null;
  if (old === n) return;
  focusState(old, false); focusState(n, true);
  focusedEl = n || null;
  if (old) { focusEvt(old, 'blur', false, n); focusEvt(old, 'focusout', true, n); }
  if (n) { focusEvt(n, 'focus', false, old); focusEvt(n, 'focusin', true, old); }
};
W.focusChanged = n => focusMove(n);
W.activeEl = () => (focusedEl && focusedEl.isConnected ? focusedEl : null);                  // the engine moved it (click, Tab, Esc)
// The engine always gets the field (an early autofocus, before layout, may not have reached it), even
// when scripts already think it has focus; only a real change fires focus events.
P.focus = function () { if (this.nodeType !== 1 || !this.isConnected) return; W.focusEl(this); if (this !== focusedEl) focusMove(this); };
P.blur = function () { if (this === focusedEl) { W.focusEl(null); focusMove(null); } };
// <form>: requestSubmit fires "submit" first (a script may cancel it); submit() does not.
FO.requestSubmit = function (sub) {
  const b = sub || this.querySelector('button:not([type]),button[type=submit],input[type=submit],input[type=image]');
  const ev = new Event('submit', { bubbles: true, cancelable: true }); ev.submitter = b || null;
  if (!this.dispatchEvent(ev)) return;
  formDefault(this, b);
};
FO.submit = function () { formDefault(this, null); };
FO.reset = function () {
  const ev = new Event('reset', { bubbles: true, cancelable: true });
  if (!this.dispatchEvent(ev)) return;
  for (const el of this.querySelectorAll('input,textarea,select')) {
    if (el.localName === 'textarea') el.removeAttribute('value');
    else if (el.localName === 'input' && /^(checkbox|radio)$/i.test(el.getAttribute('type') || '')) el.checked = el.defaultChecked;
  }
};
// form.elements: the form's controls (also those outside it with form="id"), by index and by name / id.
const ctlList = (list) => {
  const named = n => { const m = list.filter(e => e.id === n || e.getAttribute('name') === n);
    if (!m.length) return null; if (m.length === 1) return m[0];
    const r = m.slice(); r.value = (m.find(e => e.checked) || {}).value || ''; r.item = i => r[i] ?? null; return r; };
  const c = Object.assign(list.slice(), { item: i => list[i] ?? null, namedItem: named });
  for (const e of list) for (const k of [e.getAttribute('name'), e.id]) if (k && !(k in c) && !/^\d+$/.test(k)) c[k] = named(k);
  if (g.HTMLFormControlsCollection) Object.setPrototypeOf(c, g.HTMLFormControlsCollection.prototype);
  return c;
};
g.HTMLFormControlsCollection = function HTMLFormControlsCollection() { throw new TypeError('Illegal constructor'); };
g.HTMLFormControlsCollection.prototype = Object.create(Array.prototype);
g.HTMLFormControlsCollection.prototype.item = function (i) { return this[i] ?? null; };
g.HTMLFormControlsCollection.prototype.namedItem = function (n) { return this.find(e => e.id === n || e.getAttribute('name') === n) ?? null; };
def(FO, 'elements', function () {
  const own = [...this.querySelectorAll('input,select,textarea,button,fieldset,output,object')].filter(e => !e.hasAttribute('form') || e.getAttribute('form') === this.id);
  const extra = this.id ? [...doc.querySelectorAll('[form="' + CSS.escape(this.id) + '"]')].filter(e => !own.includes(e)) : [];
  return ctlList(own.concat(extra).filter(e => !(e.localName === 'input' && (e.getAttribute('type') || '').toLowerCase() === 'image')));
});
def(FO, 'length', function () { return this.elements.length; });
def(SE, 'options', function () { const l = [...this.querySelectorAll('option')]; return Object.assign(l, { item: i => l[i] ?? null, namedItem: n => l.find(o => o.id === n || o.getAttribute('name') === n) ?? null, get selectedIndex() { return l.findIndex(o => o.selected); } }); });
def(SE, 'selectedIndex', function () { const l = [...this.querySelectorAll('option')]; const i = l.findIndex(o => o.hasAttribute('selected')); return i >= 0 ? i : (l.length && !this.hasAttribute('multiple') ? 0 : -1); },
  function (v) { const l = [...this.querySelectorAll('option')]; l.forEach((o, i) => o.selected = i === (v | 0)); });
def(SE, 'selectedOptions', function () { return [...this.querySelectorAll('option')].filter(o => o.hasAttribute('selected')); });
def(SE, 'length', function () { return this.querySelectorAll('option').length; });
SE.item = function (i) { return this.querySelectorAll('option')[i] ?? null; };
SE.add = function (o, before) { const b = typeof before === 'number' ? this.querySelectorAll('option')[before] : before; this.insertBefore(o, b || null); };
for (const pr of [IN, TA, SE, BU, OU]) {
  def(pr, 'form', function () { const id = this.getAttribute('form'); return id ? doc.getElementById(id) : this.closest('form'); });
  def(pr, 'labels', function () { const r = this.id ? [...doc.querySelectorAll('label[for="' + CSS.escape(this.id) + '"]')] : []; const l = this.closest('label'); if (l && !r.includes(l)) r.push(l); return r; });
  def(pr, 'willValidate', function () { return !this.hasAttribute('disabled'); });
}
// A <form method=dialog> closes its dialog; any other form submits as the engine does it.
const formDefault = (form, sub) => {
  const m = ((sub && sub.getAttribute('formmethod')) || form.getAttribute('method') || '').toLowerCase();
  if (m === 'dialog') { const d = form.closest('dialog'); if (d) d.close(sub ? sub.value : undefined); return; }
  W.submitForm && W.submitForm(form, sub || null);
};
// <dialog>: show() opens it in place, showModal() above the page (centred, with a backdrop, the rest of the
// page inert), close() closes it with a return value and fires "close".
const topLayer = [];
DI.show = function () { if (!this.hasAttribute('open')) this.setAttribute('open', ''); };
DI.showModal = function () {
  if (this.hasAttribute('open')) { if (this.__modal) return; throw new DOMException('The dialog is already open', 'InvalidStateError'); }
  if (!this.isConnected) throw new DOMException('The dialog is not connected', 'InvalidStateError');
  this.__modal = true; topLayer.push(this);
  this.setAttribute('weave-modal', ''); this.setAttribute('open', '');
  const f = this.querySelector('[autofocus]') || this.querySelector('button,input,select,textarea,a[href],[tabindex]');
  if (f && f.focus) try { f.focus(); } catch (e) {}
};
DI.close = function (rv) {
  if (!this.hasAttribute('open')) return;
  if (rv !== undefined) this.returnValue = String(rv);
  this.removeAttribute('open'); this.removeAttribute('weave-modal'); this.__modal = false;
  const i = topLayer.indexOf(this); if (i >= 0) topLayer.splice(i, 1);
  setTimeout(() => this.dispatchEvent(new Event('close')), 0);
};
DI.requestClose = function (rv) {
  if (!this.hasAttribute('open')) return;
  if (this.dispatchEvent(new Event('cancel', { cancelable: true }))) this.close(rv);
};
def(DI, 'returnValue', function () { return this.__rv ?? ''; }, function (v) { this.__rv = String(v); });
// Popover API: [popover] elements are hidden until shown; shown ones sit above the page.
const popOpen = el => el.hasAttribute('weave-popover-open');
const popToggleEvt = (el, from, to, cancelable) => {
  const ev = new Event(cancelable ? 'beforetoggle' : 'toggle', { cancelable: !!cancelable });
  ev.oldState = from; ev.newState = to; return el.dispatchEvent(ev);
};
P.showPopover = function () {
  if (!this.hasAttribute('popover') || popOpen(this)) return;
  if (!popToggleEvt(this, 'closed', 'open', true)) return;
  if ((this.getAttribute('popover') || 'auto') !== 'manual')
    for (const o of doc.querySelectorAll('[weave-popover-open]')) if (o !== this && !o.contains(this) && (o.getAttribute('popover') || 'auto') !== 'manual') o.hidePopover();
  this.setAttribute('weave-popover-open', '');
  setTimeout(() => popToggleEvt(this, 'closed', 'open', false), 0);
};
P.hidePopover = function () {
  if (!popOpen(this)) return;
  popToggleEvt(this, 'open', 'closed', true);
  this.removeAttribute('weave-popover-open');
  setTimeout(() => popToggleEvt(this, 'open', 'closed', false), 0);
};
P.togglePopover = function (force) {
  const on = typeof force === 'boolean' ? force : (force && typeof force === 'object' && 'force' in force ? !!force.force : !popOpen(this));
  on ? this.showPopover() : this.hidePopover(); return on;
};
def(P, 'popover', function () { const v = this.getAttribute('popover'); return v == null ? null : (v === 'manual' ? 'manual' : v === 'hint' ? 'hint' : 'auto'); },
  function (v) { v == null ? this.removeAttribute('popover') : this.setAttribute('popover', String(v)); });
// What a click does after the page's listeners, unless one cancelled it: invoker commands
// (<button command commandfor>) and popover buttons (<button popovertarget>).
const activate = (ev) => {
  const t = ev.target; if (!t || t.nodeType !== 1 || !t.closest) return;
  const b = t.closest('button,input[type=button],input[type=submit],input[type=reset]');
  if (!b || b.hasAttribute('disabled')) return;
  const cf = b.getAttribute('commandfor'), cmd = (b.getAttribute('command') || '').trim();
  if (cf && cmd) {
    const tgt = doc.getElementById(cf); if (!tgt) return;
    const ce = new Event('command', { cancelable: true }); ce.command = cmd; ce.source = b;
    if (!tgt.dispatchEvent(ce)) return;
    const c = cmd.toLowerCase();
    if (c === 'show-modal' && tgt.localName === 'dialog') { if (!tgt.hasAttribute('open')) tgt.showModal(); }
    else if (c === 'close' && tgt.localName === 'dialog') tgt.close(b.value || undefined);
    else if (c === 'request-close' && tgt.localName === 'dialog') tgt.requestClose(b.value || undefined);
    else if (c === 'show-popover') tgt.showPopover();
    else if (c === 'hide-popover') tgt.hidePopover();
    else if (c === 'toggle-popover') tgt.togglePopover();
    return;
  }
  const pt = b.getAttribute('popovertarget');
  if (pt) {
    const tgt = doc.getElementById(pt); if (!tgt) return;
    const a = (b.getAttribute('popovertargetaction') || 'toggle').toLowerCase();
    a === 'show' ? tgt.showPopover() : a === 'hide' ? tgt.hidePopover() : tgt.togglePopover();
  }
};
def(BU, 'commandForElement', function () { const id = this.getAttribute('commandfor'); return id ? doc.getElementById(id) : null; },
  function (v) { v && v.id ? this.setAttribute('commandfor', v.id) : this.removeAttribute('commandfor'); });
def(BU, 'command', function () { return this.getAttribute('command') || ''; }, function (v) { this.setAttribute('command', String(v)); });
def(BU, 'popoverTargetElement', function () { const id = this.getAttribute('popovertarget'); return id ? doc.getElementById(id) : null; },
  function (v) { v && v.id ? this.setAttribute('popovertarget', v.id) : this.removeAttribute('popovertarget'); });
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
// Tree order: -1 if a comes before b, 1 if after, 0 if the same node; NaN if they are in different trees.
const treeOrder = (a, b) => {
  if (a === b) return 0;
  const ca = [], cb = [];
  for (let n = a; n; n = n.parentNode) ca.push(n);
  for (let n = b; n; n = n.parentNode) cb.push(n);
  if (ca[ca.length - 1] !== cb[cb.length - 1]) return NaN;
  let i = ca.length - 1, k = cb.length - 1;
  while (i >= 0 && k >= 0 && ca[i] === cb[k]) { i--; k--; }
  if (i < 0) return -1;                 // a is an ancestor of b
  if (k < 0) return 1;                  // b is an ancestor of a
  for (let n = ca[i].nextSibling; n; n = n.nextSibling) if (n === cb[k]) return -1;
  return 1;
};
P.compareDocumentPosition = function (o) {
  if (!o || o === this) return 0;
  const t = treeOrder(this, o);
  if (t !== t) return 1 | 32 | 2;                                   // disconnected
  if (this.contains && this.contains(o)) return 16 | 4;               // o is inside this, and follows it
  if (o.contains && o.contains(this)) return 8 | 2;                   // o contains this, and precedes it
  return t < 0 ? 4 : 2;
};
P.createEvent = function (kind) {
  const k = String(kind || '');
  return /^customevents?$/i.test(k) ? new CustomEvent('') : /^mouseevents?$/i.test(k) ? new g.MouseEvent('') : /^keyboardevents?$/i.test(k) ? new g.KeyboardEvent('') : new Event('');
};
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
  dData = Object.getOwnPropertyDescriptor(W.TextProto, 'data');
let observers = [], dynPending = 0;
let sheetsLive = 0;                    // a script made a <style> or <link>: watch insertions for its sheet
const hot = () => ceAny || dynPending > 0 || observers.length > 0 || sheetsLive > 0;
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
// Stylesheets a script adds (<style>, <link rel=stylesheet>): once the page has
// loaded, each goes into the page's styles as it joins the document (and comes
// out as it leaves); a link fires load / error, which chunk loaders wait for.
function sheetText(el) { return (el.__dynSheet ? el.textContent : '') + (el.__rules ? '\n' + el.__rules.join('\n') : ''); }
function sheetSync(el) {
  if (!el.isConnected) { if (el.__sheetOn) { el.__sheetOn = false; W.setSheet(el, null); } return; }
  if (el.localName === 'style') {
    if (W.stylesReady() || el.__rules) el.__sheetOn = W.setSheet(el, sheetText(el), doc.URL) || el.__sheetOn;
    return;
  }
  if (el.localName !== 'link' || el.__linkDone) return;
  const rel = (el.getAttribute('rel') || '').toLowerCase().split(/\s+/), href = el.getAttribute('href');
  const done = ok => { el.__linkDone = true; el.__linkState = ok ? 'loaded' : 'failed'; const e = new Event(ok ? 'load' : 'error'); e.target = el; fire(el, e); };
  if (!href) return;
  if (!rel.includes('stylesheet') || rel.includes('alternate') || !W.stylesReady()) { g.setTimeout(() => done(true), 0); return; }   // preloads; sheets read at load
  const url = new URL(href, doc.baseURI || doc.URL).href;
  el.__linkDone = true; el.__linkState = 'loading';
  // load / error always fires, in a timer of its own: a big sheet (YouTube's
  // player CSS is 560 KB) can use up this task's time on a slow machine, and a
  // page that waits for the event (YouTube builds its player then) must not hang.
  const apply = text => {
    try { if (text != null && el.isConnected) el.__sheetOn = W.setSheet(el, String(text), url); }
    catch (e) {}
    finally { el.__linkDone = false; g.setTimeout(() => done(text != null), 0); }
  };
  g.fetch(url).then(r => r.ok ? r.text() : Promise.reject(new Error('HTTP ' + r.status))).then(apply, () => {
    let text = null;            // fetch() takes http(s); data: and the rest through the engine
    try { text = W.fetchText(url); } catch (e) {}
    apply(text);
  });
}
function connected(n) {
  if (n.nodeType !== 1) return;
  if (dynPending > 0) { if (n.localName === 'script') queueScript(n); else if (n.firstChild) for (const s of n.querySelectorAll('script')) queueScript(s); }
  if (sheetsLive) { if (n.__dynSheet) sheetSync(n); else if (n.firstElementChild) for (const s of n.querySelectorAll('style,link')) if (s.__dynSheet) sheetSync(s); }
  ceEach(n, ceConnect);
}
function inserted(parent, node, kids) {
  const nodes = kids || [node];
  if (observers.length) notify('childList', parent, { addedNodes: nodes });
  if (parent.isConnected) for (const n of nodes) connected(n);
  if (sheetsLive && parent.__dynSheet && parent.localName === 'style' && parent.isConnected) sheetSync(parent);   // text put into a <style>
}
function removed(parent, node) {
  if (observers.length) notify('childList', parent, { removedNodes: [node] });
  if (parent.isConnected) ceEach(node, el => { if (el.__ce && el.disconnectedCallback) guard(el.disconnectedCallback, el); });
  if (sheetsLive) {
    if (node.nodeType === 1) {
      if (node.__sheetOn) sheetSync(node);
      else if (node.firstElementChild) for (const s of node.querySelectorAll('style,link')) if (s.__sheetOn) sheetSync(s);
    }
    if (parent.__dynSheet && parent.localName === 'style' && parent.isConnected) sheetSync(parent);
  }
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
// innerText: the text a reader sees (no script, style or template source).
const seenText = el => {
  let s = '';
  for (let c = el.firstChild; c; c = c.nextSibling) {
    if (c.nodeType === 3) s += dData.get.call(c);
    else if (c.nodeType === 1 && !/^(script|style|template|noscript|head)$/.test(c.localName)) { const t = seenText(c); s += /^(br)$/.test(c.localName) ? '\n' : (/^(p|div|li|tr|h[1-6]|section|article|header|footer|ul|ol|table|form|nav|main|aside|blockquote|pre)$/.test(c.localName) && t ? t + '\n' : t); }
  }
  return s;
};
for (const name of ['textContent', 'innerText']) Object.defineProperty(P, name, {
  get: name === 'innerText' ? function () { return this.nodeType === 1 ? (/^(script|style)$/.test(this.localName) ? dText.get.call(this) : seenText(this)) : dText.get.call(this); } : dText.get,
  configurable: true, set(v) {
  if (!observers.length) { dText.set.call(this, v); if (this.__dynSheet && this.localName === 'style') sheetSync(this); return; }
  const old = [...this.childNodes];
  dText.set.call(this, v);
  if (this.nodeType === 3 || this.nodeType === 8) notify('characterData', this, {});
  else notify('childList', this, { addedNodes: [...this.childNodes], removedNodes: old });
  if (this.__dynSheet && this.localName === 'style') sheetSync(this);
} });
for (const name of ['data', 'nodeValue']) Object.defineProperty(name === 'data' ? W.TextProto : P, name, { get: dData.get, configurable: true, set(v) {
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
// A deep clone of a <template> (or of a tree holding one) copies each template's content too.
const tplCloneFix = (src, dst) => {
  if (src.localName === 'template') {
    const sc = src.content, dc = dst.content;
    if (sc && dc && sc !== dc && !dc.firstChild) for (let k = sc.firstChild; k; k = k.nextSibling) dc.appendChild(k.cloneNode(true));
  }
  for (let a = src.firstChild, b = dst.firstChild; a && b; a = a.nextSibling, b = b.nextSibling) if (a.nodeType === 1) tplCloneFix(a, b);
};
P.cloneNode = function (deep) {
  const c = N.cloneNode.call(this, deep);
  if (deep && c && (this.nodeType === 1 || this.nodeType === 11) && (this.localName === 'template' || (this.querySelector && this.querySelector('template'))))
    tplCloneFix(this, c);
  if (ceAny) ceEach(c, ceUpgrade);
  return c;
};
P.createElement = function (name, opts) {
  const el = rawCreate.call(this, name);
  if (!el) return el;
  if (ceAny && ceDefs.has(el.localName)) ceUpgrade(el);
  else if (el.localName === 'script') { el.__dyn = true; dynPending++; }
  else if (el.localName === 'style' || el.localName === 'link') { el.__dynSheet = true; sheetsLive = 1; }
  return el;
};

// ---- walking and ranges (templating libraries use these) ----
g.NodeFilter = { SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1, SHOW_ATTRIBUTE: 2, SHOW_TEXT: 4, SHOW_CDATA_SECTION: 8, SHOW_PROCESSING_INSTRUCTION: 64,
  SHOW_COMMENT: 128, SHOW_DOCUMENT: 256, SHOW_DOCUMENT_TYPE: 512, SHOW_DOCUMENT_FRAGMENT: 1024, FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3 };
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
// DOM Range (boundary points, extract / clone / delete / insert / surround), after the DOM standard.
{
const isCD = n => n && (n.nodeType === 3 || n.nodeType === 8 || n.nodeType === 4 || n.nodeType === 7);
const nodeLen = n => isCD(n) ? n.data.length : n.childNodes.length;
const idxOf = n => { let i = 0; for (let c = n.parentNode.firstChild; c && c !== n; c = c.nextSibling) i++; return i; };
const rootOf = n => { while (n.parentNode) n = n.parentNode; return n; };
const inclAnc = (a, n) => { for (; n; n = n.parentNode) if (n === a) return true; return false; };   // a is n or an ancestor of n
const domErr = (m, name) => new g.DOMException(m, name);
// -1 / 0 / 1: boundary point (a, ao) before / equal / after (b, bo)
const cmpBP = (a, ao, b, bo) => {
  if (a === b) return ao === bo ? 0 : ao < bo ? -1 : 1;
  if (treeOrder(a, b) > 0) return -cmpBP(b, bo, a, ao);
  if (inclAnc(a, b)) { let c = b; while (c.parentNode !== a) c = c.parentNode; if (idxOf(c) < ao) return 1; }
  return -1;
};
const zero = () => ({ x: 0, y: 0, top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0, toJSON() { return this; } });
class Range {
  constructor() { this.startContainer = this.endContainer = doc; this.startOffset = this.endOffset = 0; }
  get collapsed() { return this.startContainer === this.endContainer && this.startOffset === this.endOffset; }
  get commonAncestorContainer() { let a = this.startContainer; while (a && !inclAnc(a, this.endContainer)) a = a.parentNode; return a; }
  _check(n, o) {
    if (!n || n.nodeType === 10) throw domErr('Invalid node', 'InvalidNodeTypeError');
    o = o >>> 0; if (o > nodeLen(n)) throw domErr('Offset out of range', 'IndexSizeError');
    return o;
  }
  setStart(n, o) {
    o = this._check(n, o); this.startContainer = n; this.startOffset = o;
    if (rootOf(n) !== rootOf(this.endContainer) || cmpBP(n, o, this.endContainer, this.endOffset) > 0) { this.endContainer = n; this.endOffset = o; }
  }
  setEnd(n, o) {
    o = this._check(n, o); this.endContainer = n; this.endOffset = o;
    if (rootOf(n) !== rootOf(this.startContainer) || cmpBP(n, o, this.startContainer, this.startOffset) < 0) { this.startContainer = n; this.startOffset = o; }
  }
  _par(n) { if (!n || !n.parentNode) throw domErr('Node has no parent', 'InvalidNodeTypeError'); return n.parentNode; }
  setStartBefore(n) { this.setStart(this._par(n), idxOf(n)); }
  setStartAfter(n) { this.setStart(this._par(n), idxOf(n) + 1); }
  setEndBefore(n) { this.setEnd(this._par(n), idxOf(n)); }
  setEndAfter(n) { this.setEnd(this._par(n), idxOf(n) + 1); }
  collapse(toStart) {
    if (toStart) { this.endContainer = this.startContainer; this.endOffset = this.startOffset; }
    else { this.startContainer = this.endContainer; this.startOffset = this.endOffset; }
  }
  selectNode(n) { const p = this._par(n), i = idxOf(n); this.startContainer = this.endContainer = p; this.startOffset = i; this.endOffset = i + 1; }
  selectNodeContents(n) {
    if (!n || n.nodeType === 10) throw domErr('Invalid node', 'InvalidNodeTypeError');
    this.startContainer = this.endContainer = n; this.startOffset = 0; this.endOffset = nodeLen(n);
  }
  cloneRange() { const r = new Range(); r.startContainer = this.startContainer; r.startOffset = this.startOffset; r.endContainer = this.endContainer; r.endOffset = this.endOffset; return r; }
  detach() {}
  compareBoundaryPoints(how, src) {
    const s = [this.startContainer, this.startOffset], e = [this.endContainer, this.endOffset];
    const ss = [src.startContainer, src.startOffset], se = [src.endContainer, src.endOffset];
    const [a, b] = how === 0 ? [s, ss] : how === 1 ? [e, ss] : how === 2 ? [e, se] : [s, se];
    return cmpBP(a[0], a[1], b[0], b[1]);
  }
  comparePoint(n, o) {
    if (rootOf(n) !== rootOf(this.startContainer)) throw domErr('Wrong document', 'WrongDocumentError');
    o = this._check(n, o);
    if (cmpBP(n, o, this.startContainer, this.startOffset) < 0) return -1;
    if (cmpBP(n, o, this.endContainer, this.endOffset) > 0) return 1;
    return 0;
  }
  isPointInRange(n, o) { try { return this.comparePoint(n, o) === 0; } catch (e) { return false; } }
  intersectsNode(n) {
    if (rootOf(n) !== rootOf(this.startContainer)) return false;
    const p = n.parentNode; if (!p) return true;
    const i = idxOf(n);
    return cmpBP(p, i, this.endContainer, this.endOffset) < 0 && cmpBP(p, i + 1, this.startContainer, this.startOffset) > 0;
  }
  _contents(mode) {                       // mode: 0 delete, 1 extract, 2 clone
    const frag = doc.createDocumentFragment();
    if (this.collapsed) return frag;
    const sc = this.startContainer, so = this.startOffset, ec = this.endContainer, eo = this.endOffset;
    if (sc === ec && isCD(sc)) {
      if (mode) { const c = sc.cloneNode(false); c.data = sc.data.slice(so, eo); frag.appendChild(c); }
      if (mode < 2) { sc.data = sc.data.slice(0, so) + sc.data.slice(eo); this.collapse(true); }
      return frag;
    }
    const common = this.commonAncestorContainer;
    let firstPartial = null, lastPartial = null;
    if (!inclAnc(sc, ec)) { firstPartial = sc; while (firstPartial.parentNode !== common) firstPartial = firstPartial.parentNode; }
    if (!inclAnc(ec, sc)) { lastPartial = ec; while (lastPartial.parentNode !== common) lastPartial = lastPartial.parentNode; }
    const kids = [...common.childNodes];
    const from = firstPartial ? kids.indexOf(firstPartial) + 1 : so, to = lastPartial ? kids.indexOf(lastPartial) : eo;
    const contained = kids.slice(from, to);
    let newNode, newOffset;
    if (inclAnc(sc, ec)) { newNode = sc; newOffset = so; }
    else { let r = sc; while (!inclAnc(r.parentNode, ec)) r = r.parentNode; newNode = r.parentNode; newOffset = idxOf(r) + 1; }
    if (firstPartial && isCD(firstPartial)) {
      if (mode) { const c = sc.cloneNode(false); c.data = sc.data.slice(so); frag.appendChild(c); }
      if (mode < 2) sc.data = sc.data.slice(0, so);
    } else if (firstPartial) {
      const sub = new Range(); sub.startContainer = sc; sub.startOffset = so; sub.endContainer = firstPartial; sub.endOffset = nodeLen(firstPartial);
      const inner = sub._contents(mode);
      if (mode) { const c = firstPartial.cloneNode(false); c.appendChild(inner); frag.appendChild(c); }
    }
    for (const k of contained) {
      if (mode === 2) frag.appendChild(k.cloneNode(true));
      else if (mode === 1) frag.appendChild(k);
      else k.parentNode && k.parentNode.removeChild(k);
    }
    if (lastPartial && isCD(lastPartial)) {
      if (mode) { const c = ec.cloneNode(false); c.data = ec.data.slice(0, eo); frag.appendChild(c); }
      if (mode < 2) ec.data = ec.data.slice(eo);
    } else if (lastPartial) {
      const sub = new Range(); sub.startContainer = lastPartial; sub.startOffset = 0; sub.endContainer = ec; sub.endOffset = eo;
      const inner = sub._contents(mode);
      if (mode) { const c = lastPartial.cloneNode(false); c.appendChild(inner); frag.appendChild(c); }
    }
    if (mode < 2) { this.startContainer = this.endContainer = newNode; this.startOffset = this.endOffset = newOffset; }
    return frag;
  }
  deleteContents() { this._contents(0); }
  extractContents() { return this._contents(1); }
  cloneContents() { return this._contents(2); }
  insertNode(node) {
    const sc = this.startContainer, so = this.startOffset;
    if (sc.nodeType === 8 || sc.nodeType === 7 || (sc.nodeType === 3 && !sc.parentNode)) throw domErr('Cannot insert here', 'HierarchyRequestError');
    let parent, ref;
    if (sc.nodeType === 3) { ref = sc.splitText(so); parent = ref.parentNode; }
    else { parent = sc; ref = sc.childNodes[so] || null; }
    if (ref === node) ref = node.nextSibling;
    if (node.parentNode) node.parentNode.removeChild(node);
    const at = ref ? idxOf(ref) : parent.childNodes.length;
    const add = node.nodeType === 11 ? node.childNodes.length : 1;
    parent.insertBefore(node, ref);
    if (this.collapsed) { this.endContainer = parent; this.endOffset = at + add; }
  }
  surroundContents(np) {
    const f = this.extractContents();
    while (np.firstChild) np.removeChild(np.firstChild);
    this.insertNode(np); np.appendChild(f); this.selectNode(np);
  }
  toString() {
    const sc = this.startContainer, ec = this.endContainer;
    if (sc === ec && sc.nodeType === 3) return sc.data.slice(this.startOffset, this.endOffset);
    let s = '';
    const f = this.cloneContents(), walk = n => { for (let c = n.firstChild; c; c = c.nextSibling) { if (c.nodeType === 3) s += c.data; else if (c.nodeType === 1 || c.nodeType === 11) walk(c); } };
    walk(f);
    return s;
  }
  getBoundingClientRect() {
    const els = [];
    const sc = this.startContainer;
    if (sc === this.endContainer && sc.nodeType === 1) for (let i = this.startOffset; i < this.endOffset; i++) { const c = sc.childNodes[i]; if (c && c.nodeType === 1) els.push(c); }
    if (!els.length) { const e = sc.nodeType === 1 ? sc : sc.parentElement; if (e && e.getBoundingClientRect) els.push(e); }
    if (!els.length) return zero();
    let l = Infinity, t = Infinity, r = -Infinity, b = -Infinity;
    for (const e of els) { const q = e.getBoundingClientRect(); l = Math.min(l, q.left); t = Math.min(t, q.top); r = Math.max(r, q.right); b = Math.max(b, q.bottom); }
    return { x: l, y: t, left: l, top: t, right: r, bottom: b, width: r - l, height: b - t, toJSON() { return this; } };
  }
  getClientRects() { const q = this.getBoundingClientRect(); return q.width || q.height ? [q] : []; }
  createContextualFragment(html) {
    const box = doc.createElement('div'), f = doc.createDocumentFragment();
    box.innerHTML = String(html);
    while (box.firstChild) f.appendChild(box.firstChild);
    return f;
  }
}
Object.assign(Range, { START_TO_START: 0, START_TO_END: 1, END_TO_END: 2, END_TO_START: 3 });
Object.assign(Range.prototype, { START_TO_START: 0, START_TO_END: 1, END_TO_END: 2, END_TO_START: 3 });
g.Range = Range;
g.StaticRange = class StaticRange { constructor(i) { Object.assign(this, { startContainer: i.startContainer, startOffset: i.startOffset, endContainer: i.endContainer, endOffset: i.endOffset }); } get collapsed() { return this.startContainer === this.endContainer && this.startOffset === this.endOffset; } };
P.createRange = function () { return new Range(); };
// CharacterData methods text and comment nodes lacked
const TP = W.TextProto;
const defM = (k, f) => { if (!(k in TP)) Object.defineProperty(TP, k, { value: f, writable: true, configurable: true }); };
defM('substringData', function (o, n) { return this.data.substr(o, n); });
defM('appendData', function (s) { this.data += String(s); });
defM('insertData', function (o, s) { const d = this.data; this.data = d.slice(0, o) + String(s) + d.slice(o); });
defM('deleteData', function (o, n) { const d = this.data; this.data = d.slice(0, o) + d.slice(o + n); });
defM('replaceData', function (o, n, s) { const d = this.data; this.data = d.slice(0, o) + String(s) + d.slice(o + n); });
defM('splitText', function (o) {
  const d = this.data;
  if (o > d.length) throw domErr('Offset out of range', 'IndexSizeError');
  const t = doc.createTextNode(d.slice(o));
  this.data = d.slice(0, o);
  if (this.parentNode) this.parentNode.insertBefore(t, this.nextSibling);
  return t;
});
}

class DOMTokenList {
  constructor(el, attr) { this._el = el; this._a = attr || 'class'; }
  _get() { return (this._el.getAttribute(this._a) || '').split(/\s+/).filter(Boolean); }
  _set(a) { this._el.setAttribute(this._a, a.join(' ')); }
  // relList.supports(): the link types this browser acts on (React Router asks before preloading route CSS)
  supports(v) { return this._a === 'rel' && ['stylesheet', 'preload', 'modulepreload', 'prefetch', 'preconnect', 'dns-prefetch', 'icon', 'noopener', 'noreferrer', 'nofollow'].includes(String(v).toLowerCase()); }
  get length() { return this._get().length; }
  get value() { return this._el.getAttribute(this._a) || ''; }
  set value(v) { this._el.setAttribute(this._a, String(v)); }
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
// style="..." as a Map of property -> value ("!important" kept on the value). Semicolons inside
// quotes or parentheses (url(data:...;base64,...)) do not end a declaration; custom properties keep their case.
function parseStyle(s) {
  const m = new Map();
  if (!s) return m;
  const put = part => {
    const i = part.indexOf(':');
    if (i < 0) return;
    let k = part.slice(0, i).trim();
    const v = part.slice(i + 1).trim();
    if (!k.startsWith('--')) k = k.toLowerCase();
    if (k) m.set(k, v);
  };
  let depth = 0, q = '', start = 0;
  for (let i = 0; i < s.length; i++) {
    const c = s[i];
    if (q) { if (c === '\\') i++; else if (c === q) q = ''; continue; }
    if (c === '"' || c === "'") q = c;
    else if (c === '(') depth++;
    else if (c === ')') { if (depth) depth--; }
    else if (c === ';' && !depth) { put(s.slice(start, i)); start = i + 1; }
  }
  put(s.slice(start));
  return m;
}
const IMPORTANT = /\s*!\s*important\s*$/i;
function writeStyle(el, m) { let s = ''; for (const [k, v] of m) if (v !== '') s += k + ': ' + v + '; '; el.setAttribute('style', s.trim()); }
const STYLE_PROTO = {};
function styleProxy(el) {
  const map = () => parseStyle(el.getAttribute('style'));
  const prop = n => { n = String(n); return n.startsWith('--') ? n : n.toLowerCase(); };
  const val = v => (v || '').replace(IMPORTANT, '');
  return new Proxy(STYLE_PROTO, {
    get(_, k) {
      if (k === Symbol.iterator) return function* () { yield* map().keys(); };
      if (k === Symbol.toStringTag) return 'CSSStyleDeclaration';
      if (typeof k !== 'string') return undefined;
      switch (k) {
        case 'setProperty': return (n, v, pr) => {
          const m = map(), p = prop(n);
          if (v == null || v === '') m.delete(p);
          else m.set(p, String(v).replace(IMPORTANT, '') + (String(pr || '').toLowerCase() === 'important' ? ' !important' : ''));
          writeStyle(el, m);
        };
        case 'getPropertyValue': return n => val(map().get(prop(n)));
        case 'getPropertyPriority': return n => IMPORTANT.test(map().get(prop(n)) || '') ? 'important' : '';
        case 'removeProperty': return n => { const m = map(), p = prop(n), v = val(m.get(p)); m.delete(p); writeStyle(el, m); return v; };
        case 'item': return i => [...map().keys()][i >>> 0] || '';
        case 'cssText': return el.getAttribute('style') || '';
        case 'length': return map().size;
        case 'parentRule': return null;
        case 'cssFloat': return val(map().get('float'));
        case 'toString': return () => '[object CSSStyleDeclaration]';
        case 'constructor': return g.CSSStyleDeclaration;
      }
      if (/^\d+$/.test(k)) return [...map().keys()][+k];
      return val(map().get(kebab(k)));
    },
    set(_, k, v) {
      if (typeof k !== 'string') return true;
      if (k === 'cssText') { el.setAttribute('style', String(v)); return true; }
      const m = map(), kk = k === 'cssFloat' ? 'float' : kebab(k);
      if (v == null || v === '') m.delete(kk); else m.set(kk, String(v));
      writeStyle(el, m);
      return true;
    },
    // 'transform' in el.style, for feature tests: standard and webkit-prefixed names
    has(_, k) { return typeof k === 'string' && !/^(moz|ms|o)[A-Z]/.test(k) && /^[a-zA-Z-]+$/.test(k); },
  });
}

// ---- events ----
class Event {
  constructor(type, o = {}) {
    this.type = String(type); this.bubbles = !!o.bubbles; this.cancelable = !!o.cancelable;
    this.composed = !!o.composed; this.defaultPrevented = false; this.target = null; this.currentTarget = null;
    this.timeStamp = W.now(); this.isTrusted = false; this._stop = false; this._stopNow = false; this.eventPhase = 0;
  }
  preventDefault() { if (this.cancelable && !this._passive) this.defaultPrevented = true; }
  stopPropagation() { this._stop = true; }
  stopImmediatePropagation() { this._stop = this._stopNow = true; }
  composedPath() { return this._dispatching && this._path ? this._path.slice() : []; }
}
Event.prototype.initEvent = function (type, bubbles, cancelable) { this.type = String(type); this.bubbles = !!bubbles; this.cancelable = !!cancelable; };
Event.prototype.initUIEvent = Event.prototype.initMouseEvent = Event.prototype.initKeyboardEvent = function (type, bubbles, cancelable) { this.initEvent(type, bubbles, cancelable); };
Object.assign(Event, { NONE: 0, CAPTURING_PHASE: 1, AT_TARGET: 2, BUBBLING_PHASE: 3 });
Object.defineProperty(Event.prototype, 'srcElement', { get() { return this.target; } });
Object.defineProperty(Event.prototype, 'returnValue', { get() { return !this.defaultPrevented; }, set(v) { if (!v) this.preventDefault(); } });
Object.defineProperty(Event.prototype, 'cancelBubble', { get() { return this._stop; }, set(v) { if (v) this._stop = true; } });
class CustomEvent extends Event { constructor(t, o = {}) { super(t, o); this.detail = o.detail ?? null; } initCustomEvent(t, b, c, d) { this.initEvent(t, b, c); this.detail = d ?? null; } }
g.Event = Event; g.CustomEvent = CustomEvent;
// Mouse events carry where and which button, with a browser's defaults; pointer
// and wheel events are mouse events (instanceof MouseEvent holds for them).
const MOUSE_DEF = { screenX: 0, screenY: 0, clientX: 0, clientY: 0, pageX: 0, pageY: 0, offsetX: 0, offsetY: 0, movementX: 0, movementY: 0,
  button: 0, buttons: 0, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, relatedTarget: null, detail: 0, view: null };
g.UIEvent = class UIEvent extends Event { constructor(t, o = {}) { super(t, o); this.detail = 0; this.view = null; Object.assign(this, o); } };
g.MouseEvent = class MouseEvent extends g.UIEvent {
  constructor(t, o = {}) { super(t, o); for (const k in MOUSE_DEF) if (o[k] === undefined) this[k] = MOUSE_DEF[k]; if (o.pageX === undefined) this.pageX = this.clientX; if (o.pageY === undefined) this.pageY = this.clientY; }
  get x() { return this.clientX; } get y() { return this.clientY; } get which() { return this.button + 1; }
  getModifierState(k) { return (k === 'Control' && this.ctrlKey) || (k === 'Shift' && this.shiftKey) || (k === 'Alt' && this.altKey) || (k === 'Meta' && this.metaKey); }
  initMouseEvent(t, b, c, v, d, sx, sy, cx, cy) { this.initEvent(t, b, c); Object.assign(this, { detail: d || 0, screenX: sx || 0, screenY: sy || 0, clientX: cx || 0, clientY: cy || 0 }); }
};
g.PointerEvent = class PointerEvent extends g.MouseEvent {
  constructor(t, o = {}) { super(t, o); const d = { pointerId: 1, pointerType: 'mouse', isPrimary: true, width: 1, height: 1, pressure: 0, tangentialPressure: 0, tiltX: 0, tiltY: 0, twist: 0 }; for (const k in d) if (o[k] === undefined) this[k] = d[k]; }
  getCoalescedEvents() { return [this]; } getPredictedEvents() { return []; }
};
g.WheelEvent = class WheelEvent extends g.MouseEvent { constructor(t, o = {}) { super(t, o); for (const k of ['deltaX', 'deltaY', 'deltaZ', 'deltaMode']) if (o[k] === undefined) this[k] = 0; } };
Object.assign(g.WheelEvent, { DOM_DELTA_PIXEL: 0, DOM_DELTA_LINE: 1, DOM_DELTA_PAGE: 2 });
for (const n of ['KeyboardEvent', 'FocusEvent', 'InputEvent', 'TouchEvent',
  'SubmitEvent', 'ErrorEvent', 'PopStateEvent', 'HashChangeEvent', 'MessageEvent', 'ProgressEvent',
  'AnimationEvent', 'TransitionEvent', 'StorageEvent', 'PageTransitionEvent'])
  g[n] = class extends Event { constructor(t, o = {}) { super(t, o); Object.assign(this, o); } };
for (const n of ['KeyboardEvent', 'FocusEvent', 'InputEvent', 'TouchEvent', 'CompositionEvent'])
  if (g[n] && !(g[n].prototype instanceof g.UIEvent)) { const B = g[n]; g[n] = class extends g.UIEvent { constructor(t, o = {}) { super(t, o); Object.assign(this, o); } }; Object.defineProperty(g[n], 'name', { value: n }); }
if (!g.CompositionEvent) g.CompositionEvent = class CompositionEvent extends g.UIEvent { constructor(t, o = {}) { super(t, o); this.data = o.data || ''; } };
g.CommandEvent = class CommandEvent extends Event { constructor(t, o) { super(t, o); this.command = (o && o.command) || ''; this.source = (o && o.source) || null; } };
g.ToggleEvent = class ToggleEvent extends Event { constructor(t, o) { super(t, o); this.oldState = (o && o.oldState) || ''; this.newState = (o && o.newState) || ''; } };
g.ClipboardEvent = class ClipboardEvent extends Event { constructor(t, o = {}) { super(t, o); this.clipboardData = o.clipboardData || null; } };
g.DragEvent = class DragEvent extends g.MouseEvent { constructor(t, o = {}) { super(t, o); this.dataTransfer = o.dataTransfer || null; } };
g.SecurityPolicyViolationEvent = class SecurityPolicyViolationEvent extends Event {};
g.FormDataEvent = class FormDataEvent extends Event { constructor(t, o = {}) { super(t, o); this.formData = o.formData || null; } };

// Listeners: one per (type, function, capture); once / passive / signal as in a browser.
function addL(t, fn, opt) {
  if (!fn) return;
  const self = this == null ? g : this;      // a bare addEventListener(...) in a module means the window
  const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture);
  const signal = opt && typeof opt === 'object' ? opt.signal : null;
  if (signal && signal.aborted) return;
  const l = self.__l || (self.__l = Object.create(null));   // no inherited keys: an event named "constructor" is just an event
  const list = l[t] || (l[t] = []);
  if (list.some(x => x.fn === fn && x.capture === capture)) return;
  const rec = { fn, capture, once: !!(opt && typeof opt === 'object' && opt.once), passive: !!(opt && typeof opt === 'object' && opt.passive), removed: false };
  list.push(rec);
  if (signal && signal.addEventListener) signal.addEventListener('abort', () => remL.call(self, t, fn, { capture }), { once: true });
}
function remL(t, fn, opt) {
  const self = this == null ? g : this; const l = self.__l && self.__l[t]; if (!l) return;
  const capture = typeof opt === 'boolean' ? opt : !!(opt && opt.capture);
  const i = l.findIndex(x => x.fn === fn && x.capture === capture);
  if (i >= 0) { l[i].removed = true; l.splice(i, 1); }
}
const report = e => console.error(e && e.stack ? String(e) + ' ' + e.stack : String(e));
// phase: 1 capturing, 2 at target, 3 bubbling
function fire(node, ev, phase) {
  ev.currentTarget = node; ev.eventPhase = phase || 2;
  const ls = node.__l && node.__l[ev.type];
  if (ls) for (const x of ls.slice()) {
    if (x.removed) continue;
    if (phase === 1 && !x.capture) continue;
    if (phase === 3 && x.capture) continue;
    if (x.once) remL.call(node, ev.type, x.fn, { capture: x.capture });
    if (x.passive) ev._passive = true;
    try { typeof x.fn === 'function' ? x.fn.call(node, ev) : x.fn && typeof x.fn.handleEvent === 'function' && x.fn.handleEvent(ev); } catch (e) { report(e); }
    ev._passive = false;
    if (ev._stopNow) return;
  }
  if (phase === 1) return;               // on<event> handlers listen in the bubbling phase
  const h = node['on' + ev.type];
  if (typeof h === 'function') {
    try { if (h.call(node, ev) === false) ev.preventDefault(); } catch (e) { report(e); }
  } else if (node !== g && node.nodeType === 1 && node.hasAttribute('on' + ev.type)) {
    try { if (new Function('event', node.getAttribute('on' + ev.type)).call(node, ev) === false) ev.preventDefault(); } catch (e) { report(e); }
  }
}
function dispatch(ev) {
  if (!ev.target) ev.target = this;
  if (ev._dispatching) throw new DOMException('The event is already being dispatched.', 'InvalidStateError');
  const path = [];
  for (let n = this; n; n = n.parentNode || (n.nodeType === 11 && n.host) || null) path.push(n);
  if (path[path.length - 1] === doc) path.push(g);
  ev._path = path; ev._dispatching = true;
  try {
    for (let i = path.length - 1; i > 0 && !ev._stop; i--) fire(path[i], ev, 1);
    if (!ev._stop) fire(path[0], ev, 2);
    if (ev.bubbles) for (let i = 1; i < path.length && !ev._stop; i++) fire(path[i], ev, 3);
  } finally { ev._dispatching = false; ev.eventPhase = 0; ev.currentTarget = null; ev._stop = ev._stopNow = false; }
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
P.dispatchEvent = function (ev) {
  if (this == null) return g.dispatchEvent(ev);
  const r = dispatch.call(this, ev);
  if (r && ev.type === 'click') try { activate(ev); } catch (e) {}
  return r;
};
P.click = function () {
  if (this.hasAttribute && this.hasAttribute('disabled') && /^(button|input|select|textarea)$/.test(this.localName)) return;
  this.dispatchEvent(new g.MouseEvent('click', { bubbles: true, cancelable: true, composed: true, view: g, detail: 1 }));
};
let gesture = false;
const POINTER_TYPES = /^(pointer|mouse|click$|dblclick$|auxclick$|contextmenu$)/;
W.dispatch = function (node, type, key, cx, cy) {
  let ev;
  if (type === 'wheel') {                   // key is deltaY in pixels
    const at = cx !== undefined ? { clientX: cx, clientY: cy, screenX: cx, screenY: cy, pageX: cx, pageY: cy + W.pageScrollY() } : {};
    ev = new g.WheelEvent('wheel', Object.assign({ bubbles: true, cancelable: true, composed: true, view: g, deltaX: 0, deltaY: key, deltaZ: 0, deltaMode: 0 }, at));
    ev.isTrusted = true; ev.wheelDelta = -key; ev.wheelDeltaY = -key;
    node.dispatchEvent(ev);
    return ev.defaultPrevented;
  }
  if (key !== undefined && key >= 0) {     // a key press: key is the character, or 8 / 9 / 13 / 27
    const named = { 8: 'Backspace', 9: 'Tab', 13: 'Enter', 27: 'Escape', 32: ' ' }[key];
    const ch = named || String.fromCodePoint(key), up = ch.length === 1 ? ch.toUpperCase() : '';
    const kc = named ? key : up.charCodeAt(0) < 128 ? up.charCodeAt(0) : 0;
    const code = named && key !== 32 ? named : key === 32 ? 'Space' : /[A-Z]/.test(up) ? 'Key' + up : /[0-9]/.test(up) ? 'Digit' + up : '';
    ev = new g.KeyboardEvent(type, { bubbles: true, cancelable: true, key: ch, code, keyCode: kc, which: kc, charCode: type === 'keypress' ? key : 0,
      ctrlKey: false, shiftKey: ch.length === 1 && ch !== ch.toLowerCase(), altKey: false, metaKey: false, repeat: false, location: 0, isComposing: false });
    ev.getModifierState = () => false;
  } else if (POINTER_TYPES.test(type)) {
    const at = cx !== undefined ? { clientX: cx, clientY: cy, screenX: cx, screenY: cy, pageX: cx + (g.scrollX || 0), pageY: cy + (g.scrollY || 0) } : {};
    if (cx !== undefined && node.getBoundingClientRect) { try { const r = node.getBoundingClientRect(); at.offsetX = cx - r.left; at.offsetY = cy - r.top; } catch (e) {} }
    const down = type === 'pointerdown' || type === 'mousedown';
    const o = Object.assign({ bubbles: true, cancelable: true, composed: true, view: g, button: 0, buttons: down ? 1 : 0, detail: /click|down|up/.test(type) ? 1 : 0 }, at);
    ev = new (type.startsWith('pointer') ? g.PointerEvent : g.MouseEvent)(type, o);
    if (type === 'pointerdown') ev.pressure = 0.5;
  } else ev = new Event(type, { bubbles: true, cancelable: true });
  ev.isTrusted = true;
  if (type === 'click' && W.debugClicks) W.log('click on <' + node.localName + ' class=' + (node.getAttribute && node.getAttribute('class')) + '>');
  gesture = /^(click|keydown|mousedown|mouseup|pointerdown|pointerup)$/.test(type);   // what counts as user activation (audio may start)
  if (type === 'keydown' && key === 9) kbModality = true; else if (type === 'pointerdown' || type === 'mousedown') kbModality = false;
  if (gesture) activated = true;
  try { node.dispatchEvent(ev); } finally { gesture = false; }
  return ev.defaultPrevented;
};
// The pointer moved onto another element (to/from may be null): over/out bubble, enter/leave do not.
const ptrEvt = (type, bubbles, related, cx, cy) => {
  const C = type.startsWith('pointer') ? g.PointerEvent : g.MouseEvent;
  const e = new C(type, { bubbles, cancelable: bubbles, composed: true, view: g, clientX: cx, clientY: cy, screenX: cx, screenY: cy,
    pageX: cx, pageY: cy + W.pageScrollY(), relatedTarget: related || null });
  e.isTrusted = true; return e;
};
W.hover = (to, from, cx, cy) => {
  const chain = n => { const a = []; for (let x = n; x && x.nodeType === 1; x = x.parentNode) a.push(x); return a; };
  const fc = chain(from), tc = chain(to);
  if (from && from.isConnected) {
    from.dispatchEvent(ptrEvt('pointerout', true, to, cx, cy)); from.dispatchEvent(ptrEvt('mouseout', true, to, cx, cy));
    for (const x of fc) if (!tc.includes(x)) { x.dispatchEvent(ptrEvt('pointerleave', false, to, cx, cy)); x.dispatchEvent(ptrEvt('mouseleave', false, to, cx, cy)); }
  }
  if (to) {
    to.dispatchEvent(ptrEvt('pointerover', true, from, cx, cy)); to.dispatchEvent(ptrEvt('mouseover', true, from, cx, cy));
    for (const x of tc.slice().reverse()) if (!fc.includes(x)) { x.dispatchEvent(ptrEvt('pointerenter', false, from, cx, cy)); x.dispatchEvent(ptrEvt('mouseenter', false, from, cx, cy)); }
    W.pointerMove(to, cx, cy);
  }
};
W.pointerMove = (to, cx, cy) => { if (!to) return; to.dispatchEvent(ptrEvt('pointermove', true, null, cx, cy)); to.dispatchEvent(ptrEvt('mousemove', true, null, cx, cy)); };
W.fireLoad = function () {
  if (focusedEl && focusedEl.isConnected) W.focusEl(focusedEl);   /* a focus given before layout reaches the engine now */
  for (const im of doc.querySelectorAll('img[src]')) imgWatch(im);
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
  static canParse(u) { try { parseURL(u, arguments[1]); return true; } catch (e) { return false; } }   // length 1, as specified (core-js replaces URL otherwise)
}
g.URL = URL; g.webkitURL = URL;
let curUrl = W.url;                    // history.pushState moves this; the document's base address stays W.url
const hashTo = v => {
  v = String(v);
  const old = curUrl, base = curUrl.replace(/#.*$/, '');
  curUrl = base + (v && v !== '#' ? (v[0] === '#' ? v : '#' + v) : '');
  if (old !== curUrl) g.setTimeout(() => g.dispatchEvent(new g.HashChangeEvent('hashchange', { oldURL: old, newURL: curUrl })), 0);
};
// A script leaving the page: logged with where it came from (a page that keeps
// reloading itself is otherwise a mystery), then handed to the browser.
const navTo = (u, how) => {
  let st = ''; try { st = String(new Error().stack || '').split('\n').slice(1, 4).map(x => x.trim()).join(' | '); } catch (e) {}
  W.log('nav ' + how + ' ' + String(u).slice(0, 100) + ' <- ' + st.slice(0, 300));
  W.navigate(String(u));
};
const loc = {
  get href() { return curUrl; }, set href(v) { navTo(v, 'href'); },
  get protocol() { return parseURL(curUrl).protocol; }, get host() { return parseURL(curUrl).host; },
  get hostname() { return parseURL(curUrl).hostname; }, get port() { return parseURL(curUrl).port; },
  get pathname() { return parseURL(curUrl).pathname; }, get search() { return parseURL(curUrl).search; },
  get hash() { return parseURL(curUrl).hash; }, set hash(v) { hashTo(v); }, get origin() { const p = parseURL(curUrl); return p.protocol + '//' + p.host; },
  assign(u) { navTo(u, 'assign'); }, replace(u) { navTo(u, 'replace'); }, reload() { navTo(curUrl, 'reload'); },
  toString() { return curUrl; },
};
Object.defineProperty(g, 'location', { get: () => loc, set: v => navTo(v, 'window.location='), configurable: true });
def(P, 'location', () => loc, v => navTo(v, 'document.location='));
const pushUrl = u => { if (u != null) { try { curUrl = new URL(String(u), curUrl).href; } catch (e) {} } };
g.history = { length: 1, state: null, scrollRestoration: 'auto',
  pushState(s, t, u) { this.state = s; this.length++; pushUrl(u); }, replaceState(s, t, u) { this.state = s; pushUrl(u); },
  back() {}, forward() {}, go() {} };
g.navigator = {
  // the same string the network layer sends (include/kernel.h CAREOS_HTTP_UA)
  userAgent: 'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/142.0.0.0 Safari/537.36 CareOS/10',
  appName: 'Netscape', appVersion: '5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/142.0.0.0 Safari/537.36 CareOS/10',
  appCodeName: 'Mozilla', product: 'Gecko', productSub: '20030107', platform: 'Linux x86_64', language: 'en-US', languages: ['en-US', 'en'],
  cookieEnabled: true, onLine: true, vendor: 'Google Inc.', vendorSub: '', hardwareConcurrency: 4, maxTouchPoints: 0, doNotTrack: null,
  userAgentData: (() => { const brands = [{ brand: 'Chromium', version: '142' }, { brand: 'Not_A Brand', version: '24' }];
    return { brands, mobile: false, platform: 'Linux', toJSON() { return { brands, mobile: false, platform: 'Linux' }; },
      getHighEntropyValues: () => Promise.resolve({ brands, mobile: false, platform: 'Linux', architecture: 'x86', bitness: '64', model: '',
        platformVersion: '6.0.0', uaFullVersion: '142.0.0.0', fullVersionList: [{ brand: 'Chromium', version: '142.0.0.0' }, { brand: 'Not_A Brand', version: '24.0.0.0' }], wow64: false }) }; })(),
  webdriver: false, plugins: [], mimeTypes: [], sendBeacon() { return true; }, javaEnabled() { return false; },
  clipboard: { writeText() { return Promise.resolve(); }, readText() { return Promise.resolve(''); } },
  permissions: { query() { return Promise.resolve({ state: 'denied' }); } },
  storage: { estimate() { return Promise.resolve({ quota: 0, usage: 0 }); } },
};
g.screen = { width: W.width, height: W.height, availWidth: W.width, availHeight: W.height, colorDepth: 24, pixelDepth: 24, orientation: { type: 'landscape-primary', angle: 0 } };
g.innerWidth = g.outerWidth = W.width; g.innerHeight = g.outerHeight = W.height;
g.devicePixelRatio = 1;
for (const k of ['scrollY', 'pageYOffset']) Object.defineProperty(g, k, { get: () => W.pageScrollY(), set() {}, configurable: true });
for (const k of ['scrollX', 'pageXOffset']) Object.defineProperty(g, k, { get: () => 0, set() {}, configurable: true });
W.pageScrolled = () => { const e = new Event('scroll', { bubbles: true }); doc.dispatchEvent(e); g.setTimeout(() => doc.dispatchEvent(new Event('scrollend', { bubbles: true })), 0); };
g.scrollTo = g.scroll = (x, y) => { if (x && typeof x === 'object') y = x.top === undefined ? W.pageScrollY() : x.top; W.scrollTo(0, Math.max(0, (+y || 0) | 0)); };
g.scrollBy = (x, y) => { if (x && typeof x === 'object') y = x.top; W.scrollTo(0, Math.max(0, (W.pageScrollY() + (+y || 0)) | 0)); };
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
// performance: now(), a real timeOrigin, marks and measures (mark() returns its
// entry: ChatGPT reads .startTime off it) and a navigation entry.
{
  const perfEntries = [];
  const origin = Date.now() - W.now();
  const entry = (name, type, start, dur, detail) => ({ name, entryType: type, startTime: start, duration: dur, detail: detail ?? null, toJSON() { return { name, entryType: type, startTime: start, duration: dur }; } });
  const nav = entry(String(doc.URL || ''), 'navigation', 0, 0);
  Object.assign(nav, { type: 'navigate', redirectCount: 0, fetchStart: 0, domainLookupStart: 0, domainLookupEnd: 0, connectStart: 0, connectEnd: 0,
    requestStart: 0, responseStart: 0, responseEnd: 0, domInteractive: 0, domContentLoadedEventStart: 0, domContentLoadedEventEnd: 0,
    domComplete: 0, loadEventStart: 0, loadEventEnd: 0, transferSize: 0, encodedBodySize: 0, decodedBodySize: 0, nextHopProtocol: 'http/1.1', initiatorType: 'navigation' });
  const markTime = (m, def) => m === undefined ? def : typeof m === 'number' ? m : ((perfEntries.filter(e => e.name === m && e.entryType === 'mark').pop() || {}).startTime ?? def);
  g.performance = {
    now: () => W.now(), timeOrigin: origin, timing: { navigationStart: origin, fetchStart: origin }, navigation: { type: 0, redirectCount: 0 },
    mark(name, o) { const e = entry(String(name), 'mark', o && o.startTime !== undefined ? o.startTime : W.now(), 0, o && o.detail); perfEntries.push(e); return e; },
    measure(name, a, b) {
      let s, t, detail;
      if (a && typeof a === 'object') { detail = a.detail; s = markTime(a.start, 0); t = a.end !== undefined ? markTime(a.end, W.now()) : a.duration !== undefined ? s + a.duration : W.now(); }
      else { s = markTime(a, 0); t = markTime(b, W.now()); }
      const e = entry(String(name), 'measure', s, t - s, detail); perfEntries.push(e); return e;
    },
    clearMarks(n) { for (let i = perfEntries.length - 1; i >= 0; i--) if (perfEntries[i].entryType === 'mark' && (n === undefined || perfEntries[i].name === n)) perfEntries.splice(i, 1); },
    clearMeasures(n) { for (let i = perfEntries.length - 1; i >= 0; i--) if (perfEntries[i].entryType === 'measure' && (n === undefined || perfEntries[i].name === n)) perfEntries.splice(i, 1); },
    clearResourceTimings() {}, setResourceTimingBufferSize() {},
    getEntries() { return [nav, ...perfEntries]; },
    getEntriesByName(n, t) { return [nav, ...perfEntries].filter(e => e.name === n && (!t || e.entryType === t)); },
    getEntriesByType(t) { return t === 'navigation' ? [nav] : perfEntries.filter(e => e.entryType === t); },
    toJSON() { return { timeOrigin: origin }; },
    addEventListener() {}, removeEventListener() {},
  };
}
// localStorage / sessionStorage: kept by the engine per origin (W.storeGet /
// W.storePut), so they outlive this page object: the next page of the same site
// (or a reload) finds what this one wrote.
const storeOrigin = () => { try { const p = new URL(W.url); return p.protocol + '//' + p.host; } catch (e) { return ''; } };
class Storage {
  constructor(kind) {
    this._m = new Map(); this._k = kind | 0;
    if (this._k) { const j = W.storeGet(this._k, storeOrigin()); if (j) { try { for (const [k, v] of JSON.parse(j)) this._m.set(k, v); } catch (e) {} } }
  }
  _save() { if (this._k) W.storePut(this._k, storeOrigin(), JSON.stringify([...this._m])); }
  get length() { return this._m.size; }
  key(i) { return [...this._m.keys()][i] ?? null; }
  getItem(k) { k = String(k); return this._m.has(k) ? this._m.get(k) : null; }
  setItem(k, v) { k = String(k); v = String(v); if (this._m.get(k) === v) return; this._m.set(k, v); this._save(); }
  removeItem(k) { if (this._m.delete(String(k))) this._save(); }
  clear() { if (this._m.size) { this._m.clear(); this._save(); } }
}
g.Storage = Storage; g.localStorage = new Storage(1); g.sessionStorage = new Storage(2);
const NoopObserver = class { constructor(cb) { this.cb = cb; } observe() {} unobserve() {} disconnect() {} takeRecords() { return []; } };
g.PerformanceObserver = class PerformanceObserver extends NoopObserver {};
g.PerformanceObserver.supportedEntryTypes = ['mark', 'measure', 'navigation'];
g.ReportingObserver = NoopObserver;
// ResizeObserver: an element's size once after observe(), then whenever layout
// changes it (checked a few times a second while anything is observed).
// Responsive components (YouTube's images) wait for this before choosing a source.
const roAll = new Set();
let roTimer = 0;
const roEntry = el => {
  const r = el.getBoundingClientRect(), box = [{ inlineSize: r.width, blockSize: r.height }];
  return { target: el, contentRect: { x: 0, y: 0, top: 0, left: 0, width: r.width, height: r.height, right: r.width, bottom: r.height },
    contentBoxSize: box, borderBoxSize: box, devicePixelContentBoxSize: box };
};
const roCheck = () => {
  for (const ro of roAll) {
    const changed = [];
    for (const [el, last] of ro._m) {
      const r = el.getBoundingClientRect();
      if (!last || last[0] !== r.width || last[1] !== r.height) { ro._m.set(el, [r.width, r.height]); changed.push(roEntry(el)); }
    }
    if (changed.length) guard(ro._cb, ro, changed, ro);
  }
  if (!roAll.size && roTimer) { g.clearInterval(roTimer); roTimer = 0; }
};
g.ResizeObserver = class ResizeObserver {
  constructor(cb) { this._cb = cb; this._m = new Map(); }
  observe(el) {
    if (!el || this._m.has(el)) return;
    this._m.set(el, null); roAll.add(this);
    g.setTimeout(roCheck, 0);
    if (!roTimer) roTimer = g.setInterval(roCheck, 300);
  }
  unobserve(el) { this._m.delete(el); if (!this._m.size) roAll.delete(this); }
  disconnect() { this._m.clear(); roAll.delete(this); }
};
// IntersectionObserver: measured after layout against the viewport (or root) grown
// by rootMargin, reported first on observe and then whenever an element crosses a
// threshold (checked a few times a second while anything is observed: scrolling,
// relayout). Lazy loaders (thumbnails, infinite lists) depend on it.
const ioAll = new Set();
let ioTimer = 0;
const ioMarginOf = (m, w, h) => {
  const p = String(m || '0px').trim().split(/\s+/).map((v, i) => { const n = parseFloat(v) || 0; return v.endsWith('%') ? n / 100 * (i % 2 ? w : h) : n; });
  const [a, b = a, c = a, d = b] = p;
  return { t: a, r: b, b: c, l: d };
};
const ioCheck = () => {
  for (const io of ioAll) {
    const out = [];
    const rr = io.root && io.root.nodeType === 1 ? io.root.getBoundingClientRect() : { left: 0, top: 0, right: g.innerWidth, bottom: g.innerHeight, width: g.innerWidth, height: g.innerHeight };
    const m = ioMarginOf(io.rootMargin, rr.width, rr.height);
    const rb = { left: rr.left - m.l, top: rr.top - m.t, right: rr.right + m.r, bottom: rr.bottom + m.b };
    for (const [el, last] of io._m) {
      const r = el.getBoundingClientRect();
      const ix = Math.min(r.right, rb.right) - Math.max(r.left, rb.left), iy = Math.min(r.bottom, rb.bottom) - Math.max(r.top, rb.top);
      const area = r.width * r.height;
      // an element with no box yet (just inserted, not laid out) is not intersecting, as
      // for display:none; otherwise it would be reported with an empty intersectionRect
      // and never again once laid out (YouTube's thumbnails wait for height > 0)
      const inside = ix >= 0 && iy >= 0 && el.isConnected && (r.width > 0 || r.height > 0);
      const ratio = !inside ? 0 : area > 0 ? Math.min(1, (Math.max(0, ix) * Math.max(0, iy)) / area) : 1;
      let bucket = inside ? 1 : 0;
      for (const th of io.thresholds) if (inside && th > 0 && ratio >= th) bucket++;
      // an empty intersection growing a size counts as a change: an element first laid
      // out with no height (a picture not sized yet) is reported again once it has one
      // (YouTube loads a thumbnail only for an entry whose intersectionRect has height)
      bucket = bucket * 2 + (inside && ix > 0 && iy > 0 ? 1 : 0);
      if (last === bucket) continue;
      io._m.set(el, bucket);
      const ir = inside ? { x: Math.max(r.left, rb.left), y: Math.max(r.top, rb.top), width: Math.max(0, ix), height: Math.max(0, iy) } : { x: 0, y: 0, width: 0, height: 0 };
      ir.left = ir.x; ir.top = ir.y; ir.right = ir.x + ir.width; ir.bottom = ir.y + ir.height;
      out.push({ target: el, isIntersecting: inside, intersectionRatio: ratio, boundingClientRect: r, intersectionRect: ir,
        rootBounds: { x: rb.left, y: rb.top, left: rb.left, top: rb.top, right: rb.right, bottom: rb.bottom, width: rb.right - rb.left, height: rb.bottom - rb.top },
        time: W.now(), isVisible: inside });
    }
    if (out.length) guard(io.cb, io, out, io);
  }
  if (!ioAll.size && ioTimer) { g.clearInterval(ioTimer); ioTimer = 0; }
};
g.IntersectionObserver = class IntersectionObserver {
  constructor(cb, o) {
    o = o || {}; this.cb = cb; this.root = o.root || null; this.rootMargin = o.rootMargin || '0px 0px 0px 0px';
    const th = o.threshold === undefined ? [0] : [].concat(o.threshold);
    this.thresholds = th.map(Number).sort((a, b) => a - b); this._m = new Map();
  }
  observe(el) {
    if (!el || this._m.has(el)) return;
    this._m.set(el, undefined); ioAll.add(this);
    g.setTimeout(ioCheck, 20);
    if (!ioTimer) ioTimer = g.setInterval(ioCheck, 250);
  }
  unobserve(el) { this._m.delete(el); if (!this._m.size) ioAll.delete(this); }
  disconnect() { this._m.clear(); ioAll.delete(this); }
  takeRecords() { return []; }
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
const nets = new Map(), netUrls = new Map();
W.netDone = (h, status, url, type, headers, buf) => { const cb = nets.get(h); nets.delete(h); netUrls.delete(h); if (cb) cb(status, url, type, headers, buf); };
W.netPending = () => [...netUrls.values()];            // requests in flight (a debugging aid)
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
  if (b instanceof g.FormData) return multipart(b);
  if (b && typeof b.getReader === 'function') return [null, ''];   /* a stream body is read by the caller (Request) */
  return [String(b), 'text/plain;charset=UTF-8'];
};
// Start a request; cb(status, url, type, headers, ArrayBuffer). Returns a handle, -1 (refused), or 0 (cannot: use the blocking path).
const netReq = (method, url, headers, body, cb) => {
  const h = W.netStart(method, url, headers, body);
  if (h > 0) { nets.set(h, cb); netUrls.set(h, method + ' ' + url); return h; }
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
  _take() {
    if (this.bodyUsed) return Promise.reject(new TypeError('Body has already been consumed.'));
    this.bodyUsed = true;
    if (this._src) { const s = this._src; this._src = null; return drain(s).then(b => (this._b = b)); }
    return Promise.resolve(this._b || new Uint8Array(0));
  },
  text() { return this._take().then(unutf8); },
  json() { return this.text().then(JSON.parse); },
  arrayBuffer() { return this._take().then(b => b.slice().buffer); },
  bytes() { return this._take().then(b => b.slice()); },
  blob() { return this._take().then(b => new g.Blob([b], { type: (this.headers && this.headers.get('content-type')) || '' })); },
  formData() { return this.text().then(t => { const f = new g.FormData(); for (const [k, v] of new URLSearchParams(t)) f.append(k, v); return f; }); },
};
const streamOf = owner => {
  // A ReadableStream of the body (it has arrived whole): one chunk, then done.
  if (g.ReadableStream && g.ReadableStream.prototype.pipeTo) {
    return new g.ReadableStream({ pull(c) { if (!owner.bodyUsed) { owner.bodyUsed = true; owner._streaming = true; if (owner._b.length) c.enqueue(owner._b.slice()); } c.close(); } }, { highWaterMark: 0 });
  }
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
  if (b instanceof g.FormData) return multipart(b)[0];
  if (b instanceof g.URLSearchParams) return utf8(b.toString());
  if (b && typeof b.getReader === 'function') return null;   /* a ReadableStream: read when the body is used */
  return utf8(String(b));
};
// All of a ReadableStream's chunks (strings or bytes) as one Uint8Array.
const drain = async rs => {
  const rd = rs.getReader(), parts = []; let n = 0;
  for (;;) {
    const { value, done } = await rd.read();
    if (done) break;
    const u = typeof value === 'string' ? utf8(value) : u8of(value) || utf8(String(value));
    parts.push(u); n += u.length;
  }
  const out = new Uint8Array(n); let o = 0;
  for (const p of parts) { out.set(p, o); o += p.length; }
  return out;
};
g.Response = class Response {
  constructor(body, init) {
    init = init || {}; this._b = toBody(body); this.bodyUsed = false;
    if (this._b === null) { this._src = body; this._body = body; this._b = new Uint8Array(0); }
    this.status = init.status === undefined ? 200 : init.status; this.ok = this.status >= 200 && this.status < 300;
    this.statusText = init.statusText || (this.ok ? 'OK' : ''); this.headers = init.headers instanceof Headers ? init.headers : new Headers(init.headers);
    if (typeof body === 'string' && !this.headers.has('content-type')) this.headers.set('content-type', 'text/plain;charset=UTF-8');
    if (g.FormData && body instanceof g.FormData && !this.headers.has('content-type')) { const [bb, ty] = multipart(body); this._b = bb; this.headers.set('content-type', ty); }
    this.url = init.url || ''; this.redirected = !!init.redirected; this.type = init.type || 'basic';
  }
  get body() { return this._body || (this._body = streamOf(this)); }
  clone() {
    if (this.bodyUsed) throw new TypeError('Response body is already used');
    if (this._src) { const [x, y] = this._src.tee(); this._src = this._body = x; return new g.Response(y, { status: this.status, statusText: this.statusText, headers: new Headers(this.headers), url: this.url, redirected: this.redirected }); }
    return new g.Response(this._b, { status: this.status, statusText: this.statusText, headers: new Headers(this.headers), url: this.url, redirected: this.redirected }); }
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
    if (url.startsWith('data:')) {     // data:[type][;base64],payload — decoded here, no network
      const comma = url.indexOf(',');
      if (comma < 0) return reject(new TypeError('Failed to fetch'));
      const meta = url.slice(5, comma), b64 = /;base64$/i.test(meta), type = meta.replace(/;base64$/i, '') || 'text/plain;charset=US-ASCII';
      let bytes;
      try {
        const raw = b64 ? g.atob(decodeURIComponent(url.slice(comma + 1))) : null;
        bytes = b64 ? toBytes(raw) : utf8(decodeURIComponent(url.slice(comma + 1)));
      } catch (e) { return reject(new TypeError('Failed to fetch')); }
      return resolve(new g.Response(bytes, { status: 200, url, headers: { 'content-type': type } }));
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
g.WebSocket = g.EventSource = class { constructor(u) { console.warn('not supported yet: WebSocket/EventSource ' + u); g.setTimeout(() => { if (this.onerror) this.onerror(new Event('error')); }, 0); } send() {} close() {} addEventListener() {} removeEventListener() {} };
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
// A port is a real MessagePort, so it can be sent to a worker (structured clone keeps it as it is).
// Messages wait in the receiving port until it has started (onmessage set, start(), or a listener).
g.MessagePort = class MessagePort {
  constructor() { this._l = []; this._other = null; this._q = []; this._started = false; this._closed = false; this._om = null; this._pend = false; this.onmessageerror = null; }
  get onmessage() { return this._om; }
  set onmessage(f) { this._om = f; this.start(); }
  postMessage(d) {
    const o = this._other;
    if (!o || this._closed || o._closed) return;
    o._q.push(g.structuredClone(d));
    if (o._started) o._flush();
  }
  _flush() {
    if (this._pend) return;
    this._pend = true;
    g.setTimeout(() => {
      this._pend = false;
      for (const d of this._q.splice(0)) {
        if (this._closed) return;
        const e = new g.MessageEvent('message', { data: d, ports: [] });
        try { Object.defineProperty(e, 'target', { value: this, configurable: true }); Object.defineProperty(e, 'currentTarget', { value: this, configurable: true }); } catch (x) {}
        if (typeof this._om === 'function') guard(this._om, this, e);
        for (const f of this._l.slice()) typeof f === 'function' ? guard(f, this, e) : f && typeof f.handleEvent === 'function' && guard(f.handleEvent, f, e);
      }
    }, 0);
  }
  addEventListener(t, f) { if (t === 'message' && f && !this._l.includes(f)) { this._l.push(f); this.start(); } }
  removeEventListener(t, f) { const i = this._l.indexOf(f); if (i >= 0) this._l.splice(i, 1); }
  dispatchEvent() { return true; }
  start() { this._started = true; if (this._q.length) this._flush(); }
  close() { this._closed = true; this._q.length = 0; }
};
Object.defineProperty(g.MessagePort.prototype, Symbol.toStringTag, { value: 'MessagePort', configurable: true });
g.MessageChannel = class MessageChannel {
  constructor() {
    this.port1 = new g.MessagePort(); this.port2 = new g.MessagePort();
    this.port1._other = this.port2; this.port2._other = this.port1;
  }
};
g.postMessage = d => { g.setTimeout(() => g.dispatchEvent(new g.MessageEvent('message', { data: d, origin: loc.origin, source: g })), 0); };
// structuredClone: Dates, RegExps, Maps, Sets, ArrayBuffers and views, Blobs, errors and cycles.
if (!g.structuredClone) g.structuredClone = (v, o) => {
  const seen = new Map();
  const cl = x => {
    if (x === null || typeof x !== 'object') {
      if (typeof x === 'function' || typeof x === 'symbol') throw new g.DOMException('could not be cloned', 'DataCloneError');
      return x;
    }
    if (seen.has(x)) return seen.get(x);
    let r;
    if (x instanceof Date) r = new Date(+x);
    else if (x instanceof RegExp) r = new RegExp(x.source, x.flags);
    else if (x instanceof ArrayBuffer) r = x.slice(0);
    else if (ArrayBuffer.isView(x)) { const b = cl(x.buffer); r = x instanceof DataView ? new DataView(b, x.byteOffset, x.byteLength) : new x.constructor(b, x.byteOffset, x.length); }
    else if (g.Blob && x instanceof g.Blob) r = x;
    else if (x instanceof g.MessagePort) r = x;
    else if (x instanceof Map) { r = new Map(); seen.set(x, r); for (const [k, val] of x) r.set(cl(k), cl(val)); return r; }
    else if (x instanceof Set) { r = new Set(); seen.set(x, r); for (const val of x) r.add(cl(val)); return r; }
    else if (x instanceof Error) { r = new (g[x.name] || Error)(x.message); if (x.stack) r.stack = x.stack; }
    else if (x instanceof Boolean || x instanceof Number || x instanceof String) r = Object(x.valueOf());
    else if (Array.isArray(x)) { r = new Array(x.length); seen.set(x, r); for (let i = 0; i < x.length; i++) if (i in x) r[i] = cl(x[i]); return r; }
    else if (x.nodeType !== undefined) throw new g.DOMException('could not be cloned', 'DataCloneError');
    else { r = {}; seen.set(x, r); for (const k of Object.keys(x)) r[k] = cl(x[k]); return r; }
    seen.set(x, r);
    return r;
  };
  return cl(v);
};
g.reportError = e => report(e);
// ---- more of the surface scripts expect to find ----
const zeroRect = { x: 0, y: 0, top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0, toJSON() { return this; } };
const nRect = P.getBoundingClientRect;
P.getBoundingClientRect = function () { try { return nRect.call(this) || zeroRect; } catch (e) { return zeroRect; } };
// element.attributes: a live NamedNodeMap (React empties <html>/<body> with
// "while (attrs.length) removeAttributeNode(attrs[0])").
const attrNode = (el, n) => ({ name: n, localName: n, nodeName: n, nodeType: 2, get value() { return el.getAttribute(n) ?? ''; }, set value(v) { el.setAttribute(n, v); },
  get nodeValue() { return this.value; }, get textContent() { return this.value; }, specified: true, ownerElement: el, namespaceURI: null, prefix: null });
const attrMaps = new WeakMap();
def(P, 'attributes', function () {
  if (this.nodeType !== 1) return null;
  let m = attrMaps.get(this);
  if (m) return m;
  const el = this, names = () => el.getAttributeNames();
  const base = {
    item: i => { const n = names()[i | 0]; return n === undefined ? null : attrNode(el, n); },
    getNamedItem: n => el.hasAttribute(String(n)) ? attrNode(el, String(n).toLowerCase()) : null,
    getNamedItemNS: (ns, n) => base.getNamedItem(n),
    setNamedItem: a => { const old = base.getNamedItem(a.name); el.setAttribute(a.name, a.value); return old; },
    removeNamedItem: n => { const old = base.getNamedItem(n); if (!old) throw new g.DOMException('No such attribute', 'NotFoundError'); el.removeAttribute(n); return old; },
    *[Symbol.iterator]() { for (const n of names()) yield attrNode(el, n); },
  };
  m = new Proxy(base, {
    get(t, k) {
      if (k === 'length') return names().length;
      if (typeof k === 'string' && /^\d+$/.test(k)) return base.item(+k) ?? undefined;
      if (k in t) return t[k];
      if (typeof k === 'string' && el.hasAttribute(k)) return attrNode(el, k.toLowerCase());
      return undefined;
    },
    has(t, k) { return k === 'length' || k in t || (typeof k === 'string' && (/^\d+$/.test(k) ? +k < names().length : el.hasAttribute(k))); },
    ownKeys() { return names().map((_, i) => String(i)); },
    getOwnPropertyDescriptor(t, k) { if (/^\d+$/.test(k) && +k < names().length) return { value: base.item(+k), enumerable: true, configurable: true }; return undefined; },
  });
  attrMaps.set(this, m);
  return m;
});
P.getAttributeNode = function (n) { return this.nodeType === 1 && this.hasAttribute(String(n)) ? attrNode(this, String(n).toLowerCase()) : null; };
P.getAttributeNodeNS = function (ns, n) { return this.getAttributeNode(n); };
P.removeAttributeNode = function (a) { if (!a || !this.hasAttribute(a.name)) throw new g.DOMException('No such attribute', 'NotFoundError'); this.removeAttribute(a.name); return a; };
P.setAttributeNode = P.setAttributeNodeNS = function (a) { const old = this.getAttributeNode(a.name); this.setAttribute(a.name, a.value); return old; };
// The element drawn at a viewport point (what a click there would hit), and its ancestors.
doc.elementFromPoint = (x, y) => W.hitTest(+x, +y);
doc.elementsFromPoint = (x, y) => { const out = []; for (let e = W.hitTest(+x, +y); e && e.nodeType === 1; e = e.parentNode) out.push(e); return out; };
doc.caretRangeFromPoint = () => null;
doc.createAttribute = n => { let v = ''; return { name: String(n).toLowerCase(), localName: String(n).toLowerCase(), nodeName: String(n).toLowerCase(), nodeType: 2, get value() { return v; }, set value(x) { v = String(x); }, specified: true, ownerElement: null, namespaceURI: null, prefix: null }; };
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
  if (this.localName === 'img') { srcDesc.set.call(this, v); if (v) imgWatch(this); return; }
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
    if (this.localName === 'img' && String(a).toLowerCase() === 'src') { const r = sa.call(this, a, v); if (v) imgWatch(this); return r; }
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
// <style>.sheet: rules put in with insertRule (CSS-in-JS libraries in their fast
// mode) become part of the element's sheet. <link>.sheet once it has loaded.
def(P, 'sheet', function () {
  if (this.localName === 'link') {
    // A stylesheet link has a sheet once loaded: the document's own links (the
    // engine loads them) and script-added ones that finished. ChatGPT's loader
    // reloads the whole page when a link's sheet stays null.
    const rel = (this.getAttribute('rel') || '').toLowerCase().split(/\s+/);
    if (!rel.includes('stylesheet') || !this.isConnected || this.__linkState === 'loading' || this.__linkState === 'failed') return null;
    return this.__linkSheet || (this.__linkSheet = { cssRules: [], rules: [], ownerNode: this, href: this.href, disabled: false, type: 'text/css',
      media: { mediaText: this.getAttribute('media') || '' }, insertRule() { return 0; }, deleteRule() {} });
  }
  if (this.localName !== 'style' || !this.isConnected) return null;
  if (this.__sheet) return this.__sheet;
  const el = this, rules = el.__rules || (el.__rules = []);
  sheetsLive = 1;
  return el.__sheet = {
    ownerNode: el, disabled: false, type: 'text/css', href: null, media: { mediaText: el.getAttribute('media') || '' },
    get cssRules() { return rules.map(r => ({ cssText: r, type: 1, selectorText: r.slice(0, r.indexOf('{')).trim() })); },
    get rules() { return this.cssRules; },
    insertRule(r, i) { i = i === undefined ? 0 : i | 0; if (i < 0 || i > rules.length) throw new g.DOMException('Index out of range', 'IndexSizeError'); rules.splice(i, 0, String(r)); sheetSync(el); return i; },
    deleteRule(i) { rules.splice(i | 0, 1); sheetSync(el); },
    addRule(s, b, i) { return this.insertRule(s + '{' + b + '}', i === undefined ? rules.length : i); },
    removeRule(i) { this.deleteRule(i); },
    replaceSync(t) { rules.length = 0; rules.push(String(t)); sheetSync(el); }, replace(t) { this.replaceSync(t); return Promise.resolve(this); },
  };
});
def(P, 'validity', () => ({ valid: true }));
def(P, 'assignedSlot', () => null);
def(P, 'part', function () { return new DOMTokenList(this); });
def(P, 'baseURI', () => W.url);
def(P, 'fonts', () => ({ ready: Promise.resolve(), status: 'loaded', load: () => Promise.resolve([]), check: () => true, add() {}, addEventListener() {}, removeEventListener() {}, forEach() {} }));
def(P, 'styleSheets', () => []);
// Constructable stylesheets: each sheet a document or shadow root adopts is
// mirrored into a <style> in the document's head, which the engine applies
// (shadow trees are not drawn apart, so a root's sheets apply to the page).
def(P, 'adoptedStyleSheets', function () { return this.__adopted || (this.__adopted = []); }, function (v) {
  const list = [...(v || [])].filter(s => s instanceof g.CSSStyleSheet);
  const old = this.__adopted || [];
  this.__adopted = list;
  for (const s of old) if (!list.includes(s)) s._unadopt(this);
  for (const s of list) s._adopt(this);
});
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
    createElement: n => doc.createElement(n), createElementNS: (ns, n) => doc.createElementNS(ns, n), createTextNode: t => doc.createTextNode(t),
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
W.setBlobReader(u => { const o = objUrls.get(String(u)); return o && o._b ? W.utf8Decode(o._b) : null; });
URL.createObjectURL = o => { const u = 'blob:' + (g.origin && g.origin !== 'null' ? g.origin : 'null') + '/' + g.crypto.randomUUID(); objUrls.set(u, o); return u; };
URL.revokeObjectURL = u => { objUrls.delete(String(u)); };
// FormData keeps files as files; it goes on the wire as multipart/form-data (W.multipart).
const fdVal = (v, fn) => {
  if (g.Blob && v instanceof g.Blob) {
    if (fn !== undefined || !(g.File && v instanceof g.File)) return new g.File([v], fn !== undefined ? String(fn) : (v.name || 'blob'), { type: v.type });
    return v;
  }
  return String(v);
};
g.FormData = class FormData {
  constructor(form, submitter) {
    this._p = [];
    if (form && form.querySelectorAll) for (const el of form.querySelectorAll('input,select,textarea,button')) {
      const n = el.getAttribute('name'), t = (el.getAttribute('type') || '').toLowerCase();
      if (!n || el.hasAttribute('disabled')) continue;
      if (el.localName === 'button' || t === 'submit' || t === 'image' || t === 'button' || t === 'reset') { if (el === submitter) this._p.push([n, String(el.value ?? '')]); continue; }
      if ((t === 'checkbox' || t === 'radio') && !el.hasAttribute('checked')) continue;
      if (t === 'file') { const fl = el.files && el.files.length ? [...el.files] : [new g.File([], '', { type: 'application/octet-stream' })]; for (const f of fl) this._p.push([n, f]); continue; }
      if (el.localName === 'select' && el.hasAttribute('multiple')) { for (const o of el.querySelectorAll('option[selected]')) this._p.push([n, String(o.value)]); continue; }
      this._p.push([n, String(el.value ?? '')]);
    }
  }
  append(k, v, fn) { this._p.push([String(k), fdVal(v, fn)]); }
  set(k, v, fn) {
    k = String(k); const val = fdVal(v, fn), i = this._p.findIndex(x => x[0] === k);
    if (i < 0) { this._p.push([k, val]); return; }
    this._p[i] = [k, val]; this._p = this._p.filter((x, j) => j <= i || x[0] !== k);
  }
  delete(k) { k = String(k); this._p = this._p.filter(x => x[0] !== k); }
  get(k) { k = String(k); const e = this._p.find(x => x[0] === k); return e ? e[1] : null; }
  getAll(k) { k = String(k); return this._p.filter(x => x[0] === k).map(x => x[1]); }
  has(k) { k = String(k); return this._p.some(x => x[0] === k); }
  forEach(fn, t) { this._p.forEach(([k, v]) => fn.call(t, v, k, this)); }
  entries() { return this._p.map(x => [x[0], x[1]])[Symbol.iterator](); }
  keys() { return this._p.map(x => x[0])[Symbol.iterator](); }
  values() { return this._p.map(x => x[1])[Symbol.iterator](); }
  [Symbol.iterator]() { return this.entries(); }
  toString() { return this._p.map(([k, v]) => encodeURIComponent(k) + '=' + encodeURIComponent(typeof v === 'string' ? v : v.name)).join('&'); }
};
Object.defineProperty(g.FormData.prototype, Symbol.toStringTag, { value: 'FormData', configurable: true });
// multipart/form-data body: [bytes, content type]
const multipart = f => {
  const bnd = '----WeaveFormBoundary' + Math.random().toString(36).slice(2, 10) + Date.now().toString(36);
  const enc = x => String(x).replace(/\r?\n|\r/g, '\r\n').replace(/"/g, '%22');
  const parts = []; let n = 0;
  const push = u => { parts.push(u); n += u.length; };
  for (const [k, v] of f._p) {
    const file = typeof v !== 'string';
    push(W.utf8Encode('--' + bnd + '\r\nContent-Disposition: form-data; name="' + enc(k) + '"' +
      (file ? '; filename="' + enc(v.name) + '"\r\nContent-Type: ' + (v.type || 'application/octet-stream') : '') + '\r\n\r\n'));
    push(file ? v._b : W.utf8Encode(v.replace(/\r?\n|\r/g, '\r\n')));
    push(W.utf8Encode('\r\n'));
  }
  push(W.utf8Encode('--' + bnd + '--\r\n'));
  const out = new Uint8Array(n); let o = 0;
  for (const p of parts) { out.set(p, o); o += p.length; }
  return [out, 'multipart/form-data; boundary=' + bnd];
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
g.CSSStyleSheet = class CSSStyleSheet {
  constructor(o) { this._rules = []; this._owners = new Set(); this._el = null; this.disabled = false; this.media = { mediaText: (o && o.media) || '' }; }
  get cssRules() { return this._rules.map(r => ({ cssText: r, type: 1 })); }
  get rules() { return this.cssRules; }
  _text() { return this._rules.join('\n'); }
  _sync() {
    if (!this._owners.size) { if (this._el && this._el.parentNode) N.removeChild.call(this._el.parentNode, this._el); return; }
    if (!this._el) { this._el = rawCreate.call(doc, 'style'); N.setAttribute.call(this._el, 'data-weave-adopted', ''); }
    const head = doc.head || doc.documentElement;
    if (this._el.parentNode !== head) N.appendChild.call(head, this._el);
    dText.set.call(this._el, this.disabled ? '' : this._text());
  }
  _adopt(o) { this._owners.add(o); this._sync(); }
  _unadopt(o) { this._owners.delete(o); this._sync(); }
  replaceSync(text) {                    // split at top-level rules so insertRule/deleteRule indexes work
    const s = String(text ?? ''), out = []; let depth = 0, start = 0, q = '';
    for (let i = 0; i < s.length; i++) {
      const c = s[i];
      if (q) { if (c === '\\') i++; else if (c === q) q = ''; continue; }
      if (c === '"' || c === "'") q = c;
      else if (c === '/' && s[i + 1] === '*') { const e = s.indexOf('*/', i + 2); i = e < 0 ? s.length : e + 1; }
      else if (c === '{') depth++;
      else if (c === '}') { if (--depth <= 0) { depth = 0; const r = s.slice(start, i + 1).trim(); if (r) out.push(r); start = i + 1; } }
      else if (c === ';' && depth === 0) { const r = s.slice(start, i + 1).trim(); if (r) out.push(r); start = i + 1; }
    }
    const rest = s.slice(start).trim(); if (rest) out.push(rest);
    this._rules = out; this._sync();
  }
  replace(text) { this.replaceSync(text); return Promise.resolve(this); }
  insertRule(rule, index) { index = index === undefined ? 0 : index | 0; if (index < 0 || index > this._rules.length) throw new g.DOMException('Index out of range', 'IndexSizeError'); this._rules.splice(index, 0, String(rule)); this._sync(); return index; }
  deleteRule(index) { this._rules.splice(index | 0, 1); this._sync(); }
  addRule(sel, body, index) { return this.insertRule(sel + '{' + body + '}', index === undefined ? this._rules.length : index); }
  removeRule(index) { this.deleteRule(index); }
};
g.Notification = class Notification { static requestPermission() { return Promise.resolve('denied'); } };
g.Notification.permission = 'denied';
g.Option = function (text, value) { const o = doc.createElement('option'); if (text !== undefined) o.textContent = String(text); if (value !== undefined) o.setAttribute('value', String(value)); return o; };
g.visualViewport = { width: W.width, height: W.height, scale: 1, offsetTop: 0, offsetLeft: 0, pageTop: 0, pageLeft: 0, addEventListener() {}, removeEventListener() {} };
// IndexedDB, kept in memory for the page's life (nothing is written to disk).
// Requests are EventTargets firing success / error / upgradeneeded; transactions
// commit once their requests are done (promise wrappers such as idb keep a
// transaction alive by queuing the next request from a microtask).
{
  const DE = (m, n) => new g.DOMException(m, n);
  const ktype = v => typeof v === 'number' && !isNaN(v) ? 1 : v instanceof Date && !isNaN(+v) ? 2 : typeof v === 'string' ? 3
    : (v instanceof ArrayBuffer || ArrayBuffer.isView(v)) ? 4 : Array.isArray(v) ? 5 : 0;
  const kcmp = (a, b) => {
    const ta = ktype(a), tb = ktype(b);
    if (ta !== tb) return ta < tb ? -1 : 1;
    if (ta === 2) { a = +a; b = +b; }
    if (ta === 4) { const x = u8of(a), y = u8of(b); for (let i = 0; i < Math.min(x.length, y.length); i++) if (x[i] !== y[i]) return x[i] < y[i] ? -1 : 1; return x.length === y.length ? 0 : x.length < y.length ? -1 : 1; }
    if (ta === 5) { for (let i = 0; i < Math.min(a.length, b.length); i++) { const c = kcmp(a[i], b[i]); if (c) return c; } return a.length === b.length ? 0 : a.length < b.length ? -1 : 1; }
    return a < b ? -1 : a > b ? 1 : 0;
  };
  const validKey = k => { const t = ktype(k); return t === 5 ? k.every(validKey) : t > 0; };
  const keyOf = (v, path) => {
    if (Array.isArray(path)) { const r = path.map(p => keyOf(v, p)); return r.every(x => x !== undefined) ? r : undefined; }
    if (path === '') return v;
    let o = v;
    for (const p of String(path).split('.')) { if (o == null || typeof o !== 'object' && typeof o !== 'string') return undefined; o = p === 'length' && typeof o === 'string' ? o.length : o[p]; }
    return o;
  };
  const setKey = (v, path, k) => { const ps = String(path).split('.'); let o = v; for (let i = 0; i < ps.length - 1; i++) o = o[ps[i]] ?? (o[ps[i]] = {}); o[ps[ps.length - 1]] = k; };
  class IDBKeyRange {
    constructor(lo, hi, lo_open, hi_open) { this.lower = lo; this.upper = hi; this.lowerOpen = !!lo_open; this.upperOpen = !!hi_open; }
    includes(k) {
      if (this.lower !== undefined) { const c = kcmp(k, this.lower); if (c < 0 || (c === 0 && this.lowerOpen)) return false; }
      if (this.upper !== undefined) { const c = kcmp(k, this.upper); if (c > 0 || (c === 0 && this.upperOpen)) return false; }
      return true;
    }
    static only(k) { if (!validKey(k)) throw DE('Invalid key', 'DataError'); return new IDBKeyRange(k, k, false, false); }
    static lowerBound(k, o) { return new IDBKeyRange(k, undefined, o, false); }
    static upperBound(k, o) { return new IDBKeyRange(undefined, k, false, o); }
    static bound(a, b, ao, bo) { if (kcmp(a, b) > 0) throw DE('lower > upper', 'DataError'); return new IDBKeyRange(a, b, ao, bo); }
  }
  g.IDBKeyRange = IDBKeyRange;
  const rangeOf = q => q == null ? null : q instanceof IDBKeyRange ? q : IDBKeyRange.only(q);
  const names = a => { const l = [...a].sort(); l.contains = n => l.includes(n); l.item = i => l[i] ?? null; return l; };
  const fireE = (t, type, extra) => { const e = new Event(type, { bubbles: false, cancelable: type === 'error' }); if (extra) Object.assign(e, extra); e.target = t; fire(t, e); return e; };
  const dbs = new Map();                   // name -> { version, stores: Map(name -> store data) }
  // store data: { keyPath, autoIncrement, next, recs: [[key, value]] sorted, indexes: Map(name -> {keyPath, unique, multiEntry}) }
  const find = (recs, k) => { let lo = 0, hi = recs.length; while (lo < hi) { const m = (lo + hi) >> 1; if (kcmp(recs[m][0], k) < 0) lo = m + 1; else hi = m; } return lo; };
  class IDBRequest extends g.EventTarget {
    constructor(source, tx) { super(); this.source = source; this.transaction = tx; this.readyState = 'pending'; this._r = undefined; this._e = null; this.onsuccess = this.onerror = null; }
    get result() { return this._r; } get error() { return this._e; }
  }
  class IDBOpenDBRequest extends IDBRequest { constructor() { super(null, null); this.onupgradeneeded = this.onblocked = null; } }
  g.IDBRequest = IDBRequest; g.IDBOpenDBRequest = IDBOpenDBRequest;
  class IDBTransaction extends g.EventTarget {
    constructor(db, scope, mode) {
      super(); this.db = db; this._scope = scope; this.mode = mode; this.error = null; this._q = []; this._done = false; this._undo = new Map();
      this.oncomplete = this.onerror = this.onabort = null; this.durability = 'default';
      g.setTimeout(() => this._run(), 0);
    }
    get objectStoreNames() { return names(this._scope); }
    objectStore(n) {
      if (this._done) throw DE('The transaction has finished.', 'InvalidStateError');
      if (!this._scope.includes(n) || !this.db._d.stores.has(n)) throw DE('No objectStore named ' + n, 'NotFoundError');
      return new IDBObjectStore(this, n);
    }
    _req(source, fn) {
      if (this._done) throw DE('The transaction has finished.', 'TransactionInactiveError');
      const r = new IDBRequest(source, this); this._q.push([r, fn]); return r;
    }
    _snap(n) { if (this.mode !== 'readonly' && !this._undo.has(n)) { const s = this.db._d.stores.get(n); this._undo.set(n, s ? { ...s, recs: s.recs.slice(), indexes: new Map(s.indexes) } : null); } }
    _run() {
      if (this._done) return;
      while (this._q.length && !this._done) {
        const [r, fn] = this._q.shift();
        try { r._r = fn(); r.readyState = 'done'; fireE(r, 'success'); }
        catch (e) {
          r.readyState = 'done'; r._e = e instanceof g.DOMException ? e : DE(String(e && e.message || e), 'UnknownError');
          const ev = fireE(r, 'error');
          if (!ev.defaultPrevented) { this.error = r._e; fireE(this, 'error', { target: r }); this.abort(); return; }
        }
      }
      g.setTimeout(() => {                 // requests queued from promise callbacks keep the transaction going
        if (this._done) return;
        if (this._q.length) return this._run();
        this._done = true; fireE(this, 'complete'); if (this._onfinish) this._onfinish(true);
      }, 0);
    }
    abort() {
      if (this._done) return;
      this._done = true;
      for (const [n, s] of this._undo) { if (s) this.db._d.stores.set(n, s); else this.db._d.stores.delete(n); }
      if (this._preVersion !== undefined) this.db._d.version = this._preVersion;
      for (const [r] of this._q.splice(0)) { r.readyState = 'done'; r._e = DE('The transaction was aborted.', 'AbortError'); fireE(r, 'error'); }
      if (!this.error) this.error = DE('The transaction was aborted.', 'AbortError');
      fireE(this, 'abort'); if (this._onfinish) this._onfinish(false);
    }
    commit() { /* commits once its requests are done */ }
  }
  g.IDBTransaction = IDBTransaction;
  const cursorReq = (tx, source, list, dir, keyOnly) => {
    // list: [[key, primaryKey, getValue]] already ordered for the direction
    let i = -1, req;
    const cur = {
      source, direction: dir, request: null,
      get key() { return list[i] && list[i][0]; }, get primaryKey() { return list[i] && list[i][1]; },
      continue(k) { step(k === undefined ? null : x => kcmp(x[0], k) * (dir.startsWith('prev') ? -1 : 1) >= 0); },
      continuePrimaryKey(k, pk) { step(x => { const c = kcmp(x[0], k) * (dir.startsWith('prev') ? -1 : 1); return c > 0 || (c === 0 && kcmp(x[1], pk) * (dir.startsWith('prev') ? -1 : 1) >= 0); }); },
      advance(n) { i += (n | 0) - 1; step(null); },
      update(v) { return source._store().put(v, source._isIndex ? undefined : (source._d().keyPath == null ? list[i][1] : undefined)); },
      delete() { return source._store().delete(list[i][1]); },
    };
    if (!keyOnly) Object.defineProperty(cur, 'value', { get() { return list[i] && list[i][2](); }, enumerable: true });
    const step = pred => { tx._q.push([req, () => { i++; if (pred) while (i < list.length && !pred(list[i])) i++; return i < list.length ? cur : null; }]); };
    req = new IDBRequest(source, tx); cur.request = req;
    tx._q.push([req, () => { i++; return i < list.length ? cur : null; }]);
    return req;
  };
  const dedupe = (list, dir) => { if (!dir.endsWith('unique')) return list; const out = []; for (const x of list) if (!out.length || kcmp(out[out.length - 1][0], x[0])) out.push(x); return out; };
  class IDBObjectStore {
    constructor(tx, n) { this.transaction = tx; this.name = n; this._isIndex = false; }
    _d() { const s = this.transaction.db._d.stores.get(this.name); if (!s) throw DE('Object store deleted', 'InvalidStateError'); return s; }
    _store() { return this; }
    get keyPath() { return this._d().keyPath ?? null; } get autoIncrement() { return this._d().autoIncrement; }
    get indexNames() { return names(this._d().indexes.keys()); }
    _w() { if (this.transaction.mode === 'readonly') throw DE('The transaction is read-only.', 'ReadOnlyError'); this.transaction._snap(this.name); }
    _put(v, k, noOverwrite) {
      this._w();
      const d = this._d();
      v = g.structuredClone(v);
      if (d.keyPath != null) {
        if (k !== undefined) throw DE('The object store uses in-line keys and the key parameter was provided.', 'DataError');
        k = keyOf(v, d.keyPath);
        if (k === undefined && d.autoIncrement) { k = d.next; setKey(v, d.keyPath, k); }
      } else if (k === undefined && d.autoIncrement) k = d.next;
      if (!validKey(k)) throw DE('No valid key', 'DataError');
      if (typeof k === 'number' && d.autoIncrement && k >= d.next) d.next = Math.floor(k) + 1;
      const i = find(d.recs, k), exists = i < d.recs.length && kcmp(d.recs[i][0], k) === 0;
      if (exists && noOverwrite) throw DE('Key already exists in the object store.', 'ConstraintError');
      for (const [, ix] of d.indexes) if (ix.unique) {
        const ik = keyOf(v, ix.keyPath);
        if (ik !== undefined && d.recs.some(r => kcmp(r[0], k) && keyOf(r[1], ix.keyPath) !== undefined && kcmp(keyOf(r[1], ix.keyPath), ik) === 0)) throw DE('Unique index constraint', 'ConstraintError');
      }
      if (exists) d.recs[i][1] = v; else d.recs.splice(i, 0, [k, v]);
      return k;
    }
    _sel(q, count) { const r = rangeOf(q), d = this._d(); const out = []; for (const x of d.recs) { if (!r || r.includes(x[0])) { out.push(x); if (count && out.length >= count) break; } } return out; }
    put(v, k) { return this.transaction._req(this, () => this._put(v, k, false)); }
    add(v, k) { return this.transaction._req(this, () => this._put(v, k, true)); }
    get(q) { return this.transaction._req(this, () => { const x = this._sel(q, 1)[0]; return x ? g.structuredClone(x[1]) : undefined; }); }
    getKey(q) { return this.transaction._req(this, () => { const x = this._sel(q, 1)[0]; return x ? x[0] : undefined; }); }
    getAll(q, c) { return this.transaction._req(this, () => this._sel(q, c).map(x => g.structuredClone(x[1]))); }
    getAllKeys(q, c) { return this.transaction._req(this, () => this._sel(q, c).map(x => x[0])); }
    count(q) { return this.transaction._req(this, () => this._sel(q).length); }
    delete(q) { this._w(); return this.transaction._req(this, () => { const r = rangeOf(q), d = this._d(); d.recs = d.recs.filter(x => !r.includes(x[0])); return undefined; }); }
    clear() { this._w(); return this.transaction._req(this, () => { this._d().recs = []; return undefined; }); }
    openCursor(q, dir = 'next') { const l = this._sel(q).map(x => [x[0], x[0], () => g.structuredClone(x[1])]); if (dir.startsWith('prev')) l.reverse(); return cursorReq(this.transaction, this, l, dir, false); }
    openKeyCursor(q, dir = 'next') { const l = this._sel(q).map(x => [x[0], x[0]]); if (dir.startsWith('prev')) l.reverse(); return cursorReq(this.transaction, this, l, dir, true); }
    createIndex(n, keyPath, o) {
      if (this.transaction.mode !== 'versionchange') throw DE('Not in a version change transaction', 'InvalidStateError');
      const d = this._d(); if (d.indexes.has(n)) throw DE('Index exists', 'ConstraintError');
      this.transaction._snap(this.name); d.indexes.set(n, { keyPath, unique: !!(o && o.unique), multiEntry: !!(o && o.multiEntry) });
      return this.index(n);
    }
    deleteIndex(n) { if (this.transaction.mode !== 'versionchange') throw DE('Not in a version change transaction', 'InvalidStateError'); this.transaction._snap(this.name); this._d().indexes.delete(n); }
    index(n) { if (!this._d().indexes.has(n)) throw DE('No index named ' + n, 'NotFoundError'); return new IDBIndex(this, n); }
  }
  g.IDBObjectStore = IDBObjectStore;
  class IDBIndex {
    constructor(store, n) { this.objectStore = store; this.name = n; this._isIndex = true; }
    _store() { return this.objectStore; }
    _ix() { return this.objectStore._d().indexes.get(this.name); }
    get keyPath() { return this._ix().keyPath; } get unique() { return this._ix().unique; } get multiEntry() { return this._ix().multiEntry; }
    _d() { return this.objectStore._d(); }
    _entries(q) {                           // [indexKey, primaryKey, record] sorted by index key, then primary key
      const ix = this._ix(), r = rangeOf(q), out = [];
      for (const rec of this.objectStore._d().recs) {
        const k = keyOf(rec[1], ix.keyPath);
        if (k === undefined) continue;
        const ks = ix.multiEntry && Array.isArray(k) ? [...new Set(k.filter(validKey))] : validKey(k) ? [k] : [];
        for (const one of ks) if (!r || r.includes(one)) out.push([one, rec[0], rec]);
      }
      return out.sort((a, b) => kcmp(a[0], b[0]) || kcmp(a[1], b[1]));
    }
    get(q) { return this.objectStore.transaction._req(this, () => { const x = this._entries(q)[0]; return x ? g.structuredClone(x[2][1]) : undefined; }); }
    getKey(q) { return this.objectStore.transaction._req(this, () => { const x = this._entries(q)[0]; return x ? x[1] : undefined; }); }
    getAll(q, c) { return this.objectStore.transaction._req(this, () => this._entries(q).slice(0, c || undefined).map(x => g.structuredClone(x[2][1]))); }
    getAllKeys(q, c) { return this.objectStore.transaction._req(this, () => this._entries(q).slice(0, c || undefined).map(x => x[1])); }
    count(q) { return this.objectStore.transaction._req(this, () => this._entries(q).length); }
    openCursor(q, dir = 'next') { let l = this._entries(q).map(x => [x[0], x[1], () => g.structuredClone(x[2][1])]); if (dir.startsWith('prev')) l.reverse(); return cursorReq(this.objectStore.transaction, this, dedupe(l, dir), dir, false); }
    openKeyCursor(q, dir = 'next') { let l = this._entries(q).map(x => [x[0], x[1]]); if (dir.startsWith('prev')) l.reverse(); return cursorReq(this.objectStore.transaction, this, dedupe(l, dir), dir, true); }
  }
  g.IDBIndex = IDBIndex;
  class IDBDatabase extends g.EventTarget {
    constructor(name, d) { super(); this.name = name; this._d = d; this._closed = false; this._vtx = null; this.onversionchange = this.onclose = this.onabort = this.onerror = null; }
    get version() { return this._d.version; }
    get objectStoreNames() { return names(this._d.stores.keys()); }
    createObjectStore(n, o) {
      if (!this._vtx || this._vtx._done) throw DE('Not in a version change transaction', 'InvalidStateError');
      if (this._d.stores.has(n)) throw DE('Object store exists', 'ConstraintError');
      const keyPath = o && o.keyPath != null ? o.keyPath : null;
      this._vtx._snap(n);
      this._d.stores.set(n, { keyPath, autoIncrement: !!(o && o.autoIncrement), next: 1, recs: [], indexes: new Map() });
      this._vtx._scope.push(n);
      return new IDBObjectStore(this._vtx, n);
    }
    deleteObjectStore(n) {
      if (!this._vtx || this._vtx._done) throw DE('Not in a version change transaction', 'InvalidStateError');
      if (!this._d.stores.has(n)) throw DE('No objectStore named ' + n, 'NotFoundError');
      this._vtx._snap(n); this._d.stores.delete(n);
    }
    transaction(scope, mode = 'readonly') {
      if (this._closed) throw DE('The database connection is closing.', 'InvalidStateError');
      const s = [].concat(scope).map(String);
      for (const n of s) if (!this._d.stores.has(n)) throw DE('No objectStore named ' + n, 'NotFoundError');
      return new IDBTransaction(this, s, mode === 'readwrite' ? 'readwrite' : 'readonly');
    }
    close() { this._closed = true; }
  }
  g.IDBDatabase = IDBDatabase;
  g.IDBCursor = g.IDBCursorWithValue = class IDBCursor {};
  g.IDBVersionChangeEvent = class IDBVersionChangeEvent extends Event { constructor(t, o = {}) { super(t, o); this.oldVersion = o.oldVersion ?? 0; this.newVersion = o.newVersion ?? null; } };
  g.IDBFactory = class IDBFactory {};
  g.indexedDB = Object.assign(Object.create(g.IDBFactory.prototype), {
    open(name, version) {
      name = String(name);
      if (version !== undefined && (!(version >= 1) || version !== Math.floor(version))) throw new TypeError('The version must be a positive integer');
      const req = new IDBOpenDBRequest();
      g.setTimeout(() => {
        let d = dbs.get(name);
        const old = d ? d.version : 0, want = version === undefined ? (old || 1) : version;
        if (want < old) { req.readyState = 'done'; req._e = DE('The requested version (' + want + ') is less than the existing version (' + old + ').', 'VersionError'); fireE(req, 'error'); return; }
        if (!d) { d = { version: 0, stores: new Map() }; dbs.set(name, d); }
        const db = new IDBDatabase(name, d);
        req._r = db;
        if (want > old) {
          const tx = new IDBTransaction(db, [...d.stores.keys()], 'versionchange');
          tx._preVersion = old; d.version = want; db._vtx = tx; req.transaction = tx;
          tx._onfinish = ok => {
            db._vtx = null; req.transaction = null; req.readyState = 'done';
            if (ok) fireE(req, 'success');
            else { if (old === 0) dbs.delete(name); req._r = undefined; req._e = DE('The upgrade was aborted.', 'AbortError'); fireE(req, 'error'); }
          };
          req.readyState = 'done';
          try { fireE(req, 'upgradeneeded', { oldVersion: old, newVersion: want }); } catch (e) { tx.abort(); }
        } else { req.readyState = 'done'; fireE(req, 'success'); }
      }, 0);
      return req;
    },
    deleteDatabase(name) {
      const req = new IDBOpenDBRequest();
      g.setTimeout(() => { const d = dbs.get(String(name)); dbs.delete(String(name)); req.readyState = 'done'; req._r = undefined; fireE(req, 'success', { oldVersion: d ? d.version : 0, newVersion: null }); }, 0);
      return req;
    },
    databases() { return Promise.resolve([...dbs].map(([name, d]) => ({ name, version: d.version }))); },
    cmp(a, b) { if (!validKey(a) || !validKey(b)) throw DE('Invalid key', 'DataError'); return kcmp(a, b); },
  });
}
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
// Web Streams: ReadableStream / WritableStream / TransformStream and the text coders,
// queue-based. React streams its first render through them (ChatGPT's inline
// scripts enqueue chunks into a stream an early script starts), and fetch bodies
// can be read as one.
{
  const RS = class ReadableStream {
    constructor(src, strat) {
      src = src || {}; strat = strat || {};
      this._src = src; this._q = []; this._reads = []; this._state = 'readable'; this._err = undefined; this._locked = null;
      this._hwm = strat.highWaterMark ?? 1; this._pulling = false; this._started = false; this._closeReq = false;
      this._closed = new Promise((res, rej) => { this._closedRes = res; this._closedRej = rej; }); this._closed.catch(() => {});
      const s = this;
      this._c = {
        get desiredSize() { return s._state === 'readable' ? s._hwm - s._q.length : s._state === 'closed' ? 0 : null; },
        enqueue(ch) {
          if (s._state !== 'readable' || s._closeReq) throw new TypeError('ReadableStream is closed');
          if (s._reads.length) s._reads.shift().res({ value: ch, done: false }); else s._q.push(ch);
        },
        close() { if (s._closeReq || s._state !== 'readable') return; s._closeReq = true; if (!s._q.length) s._finish(); },
        error(e) { s._fail(e); },
        byobRequest: null,
      };
      const r = src.start ? src.start(this._c) : undefined;       // start runs synchronously, as specified
      Promise.resolve(r).then(() => { this._started = true; this._pull(); }, e => this._fail(e));
    }
    _finish() { if (this._state !== 'readable') return; this._state = 'closed'; for (const r of this._reads.splice(0)) r.res({ value: undefined, done: true }); this._closedRes(); }
    _fail(e) { if (this._state !== 'readable') return; this._state = 'errored'; this._err = e; this._q = []; for (const r of this._reads.splice(0)) r.rej(e); this._closedRej(e); }
    _pull() {
      if (!this._started || this._pulling || this._state !== 'readable' || this._closeReq || !this._src.pull) return;
      if (this._q.length >= this._hwm && !this._reads.length) return;
      this._pulling = true;
      Promise.resolve().then(() => this._src.pull(this._c)).then(() => { this._pulling = false; this._pull(); }, e => this._fail(e));
    }
    _read() {
      if (this._q.length) {
        const v = this._q.shift();
        if (this._closeReq && !this._q.length) this._finish(); else this._pull();
        return Promise.resolve({ value: v, done: false });
      }
      if (this._state === 'closed') return Promise.resolve({ value: undefined, done: true });
      if (this._state === 'errored') return Promise.reject(this._err);
      return new Promise((res, rej) => { this._reads.push({ res, rej }); this._pull(); });
    }
    get locked() { return !!this._locked; }
    cancel(reason) {
      if (this._locked) return Promise.reject(new TypeError('ReadableStream is locked'));
      return this._cancel(reason);
    }
    _cancel(reason) { this._q = []; this._finish(); return Promise.resolve(this._src.cancel && this._src.cancel(reason)).then(() => undefined); }
    getReader(o) {
      if (this._locked) throw new TypeError('ReadableStream is locked');
      const s = this;
      const rd = {
        read: () => s._locked === rd ? s._read() : Promise.reject(new TypeError('reader released')),
        releaseLock() { if (s._locked === rd) s._locked = null; },
        cancel: reason => s._cancel(reason),
        get closed() { return s._closed; },
      };
      if (o && o.mode === 'byob') rd.read = view => s._read().then(r => { if (r.done) return { value: view, done: true }; const u = u8of(r.value); const n = Math.min(u.length, view.byteLength); new Uint8Array(view.buffer, view.byteOffset, n).set(u.subarray(0, n)); if (n < u.length) s._q.unshift(u.subarray(n)); return { value: new view.constructor(view.buffer, view.byteOffset, n / (view.BYTES_PER_ELEMENT || 1)), done: false }; });
      this._locked = rd;
      return rd;
    }
    pipeThrough(t, o) { this.pipeTo(t.writable, o).catch(() => {}); return t.readable; }
    async pipeTo(ws, o) {
      o = o || {};
      const rd = this.getReader(), wr = ws.getWriter();
      try {
        for (;;) {
          if (o.signal && o.signal.aborted) throw o.signal.reason || new g.DOMException('Aborted', 'AbortError');
          const { value, done } = await rd.read();
          if (done) break;
          await wr.write(value);
        }
        if (!o.preventClose) await wr.close();
      } catch (e) { if (!o.preventAbort) wr.abort(e).catch(() => {}); if (!o.preventCancel) this._cancel(e); throw e; }
      finally { rd.releaseLock(); wr.releaseLock(); }
    }
    tee() {
      const rd = this.getReader(); let ca, cb;
      const a = new RS({ start(c) { ca = c; } }), b = new RS({ start(c) { cb = c; } });
      (async () => {
        try { for (;;) { const { value, done } = await rd.read(); if (done) { ca.close(); cb.close(); return; } ca.enqueue(value); cb.enqueue(value); } }
        catch (e) { ca.error(e); cb.error(e); }
      })();
      return [a, b];
    }
    async *values(o) {
      const rd = this.getReader();
      try { for (;;) { const { value, done } = await rd.read(); if (done) return; yield value; } }
      finally { if (!(o && o.preventCancel)) this._cancel(); rd.releaseLock(); }
    }
    [Symbol.asyncIterator](o) { return this.values(o); }
    static from(src) {
      const it = src[Symbol.asyncIterator] ? src[Symbol.asyncIterator]() : src[Symbol.iterator]();
      return new RS({ async pull(c) { const { value, done } = await it.next(); if (done) c.close(); else c.enqueue(value); }, cancel(r) { return it.return && it.return(r); } }, { highWaterMark: 0 });
    }
  };
  const WS = class WritableStream {
    constructor(sink, strat) {
      sink = sink || {};
      this._sink = sink; this._state = 'writable'; this._err = undefined; this._locked = null;
      const ac = new g.AbortController(), s = this;
      this._c = { error(e) { if (s._state === 'writable') { s._state = 'errored'; s._err = e; } }, signal: ac.signal };
      this._ac = ac;
      this._chain = Promise.resolve(sink.start ? sink.start(this._c) : undefined);
      this._chain.catch(e => this._c.error(e));
      this._closed = new Promise((res, rej) => { this._closedRes = res; this._closedRej = rej; }); this._closed.catch(() => {});
    }
    get locked() { return !!this._locked; }
    _do(f) {
      const p = this._chain.then(() => { if (this._state === 'errored') throw this._err; return f(); });
      this._chain = p.catch(e => { this._c.error(e); this._closedRej(e); });
      return p.then(() => undefined);
    }
    _write(ch) { return this._do(() => this._sink.write ? this._sink.write(ch, this._c) : undefined); }
    _close() { return this._do(() => { this._state = 'closed'; return Promise.resolve(this._sink.close ? this._sink.close() : undefined).then(() => this._closedRes()); }); }
    _abort(r) { if (this._state === 'closed') return Promise.resolve(); this._state = 'errored'; this._err = r; this._ac.abort(r); this._closedRej(r); return Promise.resolve(this._sink.abort ? this._sink.abort(r) : undefined).then(() => undefined); }
    getWriter() {
      if (this._locked) throw new TypeError('WritableStream is locked');
      const s = this;
      const w = {
        write: ch => s._write(ch), close: () => s._close(), abort: r => s._abort(r),
        releaseLock() { if (s._locked === w) s._locked = null; },
        get desiredSize() { return s._state === 'writable' ? 1 : 0; }, get ready() { return Promise.resolve(); }, get closed() { return s._closed; },
      };
      this._locked = w;
      return w;
    }
    close() { if (this._locked) return Promise.reject(new TypeError('WritableStream is locked')); return this._close(); }
    abort(r) { if (this._locked) return Promise.reject(new TypeError('WritableStream is locked')); return this._abort(r); }
  };
  const TS = class TransformStream {
    constructor(tr, ws, rs) {
      tr = tr || {};
      let rc;
      this.readable = new RS({ start(c) { rc = c; } }, rs);
      const tc = { enqueue: ch => rc.enqueue(ch), error: e => rc.error(e), terminate: () => { try { rc.close(); } catch (e) {} }, get desiredSize() { return rc.desiredSize; } };
      const started = tr.start ? tr.start(tc) : undefined;
      this.writable = new WS({
        start: () => started,
        write: ch => tr.transform ? tr.transform(ch, tc) : tc.enqueue(ch),
        close: () => Promise.resolve(tr.flush ? tr.flush(tc) : undefined).then(() => { try { rc.close(); } catch (e) {} }),
        abort: e => rc.error(e),
      }, ws);
    }
  };
  g.ReadableStream = RS; g.WritableStream = WS; g.TransformStream = TS;
  g.ReadableStreamDefaultReader = class ReadableStreamDefaultReader { constructor(s) { return s.getReader(); } };
  g.ByteLengthQueuingStrategy = class ByteLengthQueuingStrategy { constructor(o) { this.highWaterMark = o.highWaterMark; } size(c) { return c.byteLength; } };
  g.CountQueuingStrategy = class CountQueuingStrategy { constructor(o) { this.highWaterMark = o.highWaterMark; } size() { return 1; } };
  g.TextEncoderStream = class TextEncoderStream extends TS {
    constructor() { const e = new g.TextEncoder(); super({ transform(ch, c) { const b = e.encode(String(ch)); if (b.length) c.enqueue(b); } }); }
    get encoding() { return 'utf-8'; }
  };
  g.TextDecoderStream = class TextDecoderStream extends TS {
    constructor(label) {
      let rest = new Uint8Array(0);
      super({
        transform(ch, c) {          // hold back a character split across chunks
          let u = u8of(ch); if (!u) return;
          if (rest.length) { const m = new Uint8Array(rest.length + u.length); m.set(rest); m.set(u, rest.length); u = m; }
          let end = u.length, i = end - 1, back = 0;
          while (i >= 0 && back < 3 && (u[i] & 0xC0) === 0x80) { i--; back++; }
          if (i >= 0) { const b = u[i], need = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1; if (end - i < need) end = i; }
          rest = u.slice(end);
          const s = W.utf8Decode(u.subarray(0, end)); if (s) c.enqueue(s);
        },
        flush(c) { if (rest.length) c.enqueue(W.utf8Decode(rest)); },
      });
      this._label = String(label || 'utf-8');
    }
    get encoding() { return 'utf-8'; }
  };
}
// FileList: what <input type=file>.files and DataTransfer.files hold.
g.FileList = class FileList {
  constructor(files) { const l = files || []; for (let i = 0; i < l.length; i++) this[i] = l[i]; Object.defineProperty(this, 'length', { value: l.length }); }
  item(i) { return this[i] ?? null; }
  *[Symbol.iterator]() { for (let i = 0; i < this.length; i++) yield this[i]; }
};
def(IN, 'files', function () { const t = (this.getAttribute('type') || '').toLowerCase(); return t === 'file' ? (this.__files || (this.__files = new g.FileList([]))) : null; },
  function (v) { if (v instanceof g.FileList) this.__files = v; });
// Web Crypto keys: the type exists (scripts test instanceof); crypto.subtle has no algorithms.
g.CryptoKey = class CryptoKey {};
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
  constructor(label, o) { this._l = String(label || 'utf-8').trim().toLowerCase(); this.fatal = !!(o && o.fatal); this.ignoreBOM = !!(o && o.ignoreBOM); this._pend = null; this._bom = false; }
  get encoding() { return /^(utf-?8|unicode-1-1-utf-8)$/.test(this._l) ? 'utf-8' : this._l; }
  decode(a, o) {
    const stream = !!(o && o.stream);
    let u = a == null ? new Uint8Array(0) : u8of(a);
    if (!u) return '';
    if (this.encoding === 'utf-8') {
      // a character cut between chunks waits for the rest (decode(x, {stream: true}))
      if (this._pend && this._pend.length) { const m = new Uint8Array(this._pend.length + u.length); m.set(this._pend); m.set(u, this._pend.length); u = m; this._pend = null; }
      let end = u.length;
      if (stream) {
        let i = end - 1, back = 0;
        while (i >= 0 && back < 4 && (u[i] & 0xC0) === 0x80) { i--; back++; }
        if (i >= 0) { const b = u[i], need = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1; if (need > end - i) end = i; }
        if (end < u.length) this._pend = u.slice(end);
      }
      let s = end ? W.utf8Decode(end === u.length ? u : u.subarray(0, end)) : '';
      if (!this._bom && !this.ignoreBOM && s.charCodeAt(0) === 0xFEFF) s = s.slice(1);
      if (s.length) this._bom = true;
      if (!stream) this._bom = false;
      if (this.fatal && s.includes('\uFFFD')) throw new TypeError('The encoded data was not valid for encoding utf-8');
      return s;
    }
    if (/^(utf-?16(le)?)$/.test(this._l)) { let s = ''; for (let i = 0; i + 1 < u.length; i += 2) s += String.fromCharCode(u[i] | u[i + 1] << 8); return s; }
    if (/latin|ascii|iso-8859|windows-125/.test(this._l)) { let s = ''; for (let i = 0; i < u.length; i += 8192) s += String.fromCharCode.apply(null, u.subarray(i, i + 8192)); return s; }
    return W.utf8Decode(u);
  }
};
g.getSelection = () => ({ rangeCount: 0, removeAllRanges() {}, addRange() {}, toString() { return ''; } });
// ---- Intl (en-US): QuickJS has none. Numbers, dates, relative times, plurals, lists, collation. ----
{
const I = g.Intl = g.Intl || {};
const LOC = 'en-US';
const locs = l => (Array.isArray(l) ? l : l ? [l] : []).map(String);
const mk = (name, init, proto, statics) => {
  const C = function (l, o) {
    if (!new.target) return new C(l, o);
    init.call(this, l, o == null ? {} : Object(o));
  };
  Object.defineProperty(C, 'name', { value: name });
  Object.assign(C.prototype, proto);
  Object.defineProperty(C.prototype, Symbol.toStringTag, { value: 'Intl.' + name, configurable: true });
  C.supportedLocalesOf = l => locs(l);
  if (statics) Object.assign(C, statics);
  return C;
};
// ---------- numbers ----------
const CUR = { USD: '$', EUR: '€', GBP: '£', JPY: '¥', INR: '₹', CNY: 'CN¥', KRW: '₩', CAD: 'CA$', AUD: 'A$', MXN: 'MX$', BRL: 'R$',
  HKD: 'HK$', NZD: 'NZ$', TWD: 'NT$', ILS: '₪', VND: '₫', XAF: 'FCFA', PHP: '₱', RUB: 'RUB', CHF: 'CHF', SEK: 'SEK', NOK: 'NOK', DKK: 'DKK', PLN: 'PLN', TRY: 'TRY', ZAR: 'ZAR' };
const NARROW = { CAD: '$', AUD: '$', MXN: '$', HKD: '$', NZD: '$', TWD: '$', CNY: '¥', RUB: '₽', TRY: '₺', PLN: 'zł', SEK: 'kr', NOK: 'kr', DKK: 'kr', ZAR: 'R' };
const CURNAME = { USD: ['US dollar', 'US dollars'], EUR: ['euro', 'euros'], GBP: ['British pound', 'British pounds'], JPY: ['Japanese yen', 'Japanese yen'],
  INR: ['Indian rupee', 'Indian rupees'], CAD: ['Canadian dollar', 'Canadian dollars'], AUD: ['Australian dollar', 'Australian dollars'], CNY: ['Chinese yuan', 'Chinese yuan'] };
const CURDIG = { JPY: 0, KRW: 0, VND: 0, CLP: 0, ISK: 0, HUF: 2, TWD: 2, XAF: 0 };
const UNITS = { // short, long singular, long plural, narrow
  byte: ['byte', 'byte', 'bytes', 'B'], kilobyte: ['kB', 'kilobyte', 'kilobytes', 'kB'], megabyte: ['MB', 'megabyte', 'megabytes', 'MB'],
  gigabyte: ['GB', 'gigabyte', 'gigabytes', 'GB'], terabyte: ['TB', 'terabyte', 'terabytes', 'TB'], petabyte: ['PB', 'petabyte', 'petabytes', 'PB'],
  bit: ['bit', 'bit', 'bits', 'bit'], kilobit: ['kb', 'kilobit', 'kilobits', 'kb'], megabit: ['Mb', 'megabit', 'megabits', 'Mb'], gigabit: ['Gb', 'gigabit', 'gigabits', 'Gb'],
  percent: ['%', 'percent', 'percent', '%'], millisecond: ['ms', 'millisecond', 'milliseconds', 'ms'], second: ['sec', 'second', 'seconds', 's'],
  minute: ['min', 'minute', 'minutes', 'm'], hour: ['hr', 'hour', 'hours', 'h'], day: ['day', 'day', 'days', 'd'], week: ['wk', 'week', 'weeks', 'w'],
  month: ['mth', 'month', 'months', 'm'], year: ['yr', 'year', 'years', 'y'], meter: ['m', 'meter', 'meters', 'm'], kilometer: ['km', 'kilometer', 'kilometers', 'km'],
  centimeter: ['cm', 'centimeter', 'centimeters', 'cm'], millimeter: ['mm', 'millimeter', 'millimeters', 'mm'], mile: ['mi', 'mile', 'miles', 'mi'],
  foot: ['ft', 'foot', 'feet', '′'], inch: ['in', 'inch', 'inches', '″'], kilogram: ['kg', 'kilogram', 'kilograms', 'kg'], gram: ['g', 'gram', 'grams', 'g'],
  pound: ['lb', 'pound', 'pounds', 'lb'], ounce: ['oz', 'ounce', 'ounces', 'oz'], liter: ['L', 'liter', 'liters', 'L'], milliliter: ['mL', 'milliliter', 'milliliters', 'mL'],
  celsius: ['°C', 'degree Celsius', 'degrees Celsius', '°C'], fahrenheit: ['°F', 'degree Fahrenheit', 'degrees Fahrenheit', '°'],
  'kilometer-per-hour': ['km/h', 'kilometer per hour', 'kilometers per hour', 'km/h'], 'mile-per-hour': ['mph', 'mile per hour', 'miles per hour', 'mph'] };
const SPACE_UNIT = u => !/^(percent|celsius|fahrenheit)$/.test(u);
// digits of |x| rounded to frac places (half-expand), as strings: [int, frac]
// (on the shortest decimal form of x, as ICU does: 1.005 -> 1.01)
const plain = x => {
  const s = String(Math.abs(x)); if (!/e/i.test(s)) return s;
  const [m, e] = s.split(/e/i), [i, f = ''] = m.split('.'), digits = i + f, point = i.length + Number(e);
  if (point <= 0) return '0.' + '0'.repeat(-point) + digits;
  if (point >= digits.length) return digits + '0'.repeat(point - digits.length);
  return digits.slice(0, point) + '.' + digits.slice(point);
};
const fixed = (x, frac) => {
  if (!isFinite(x)) return [String(x), ''];
  frac = Math.max(0, frac | 0);
  const [i, f = ''] = plain(x).split('.');
  if (f.length <= frac) return [i, f.padEnd(frac, '0')];
  let digits = i + f.slice(0, frac);
  if (f.charCodeAt(frac) >= 53) {
    const a = digits.split(''); let k = a.length - 1;
    for (; k >= 0; k--) { if (a[k] === '9') a[k] = '0'; else { a[k] = String(+a[k] + 1); break; } }
    if (k < 0) a.unshift('1');
    digits = a.join('');
  }
  const il = digits.length - frac;
  return [digits.slice(0, il).replace(/^0+(?=\d)/, '') || '0', digits.slice(il)];
};
const roundSig = (x, sig) => { if (x === 0) return 0; const p = sig - Math.floor(Math.log10(Math.abs(x))) - 1; const r = Number(Math.round(Number(Math.abs(x) + 'e' + p)) + 'e' + -p); return x < 0 ? -r : r; };
const group = (s, on) => on === false ? s : s.replace(/\B(?=(\d{3})+(?!\d))/g, ',');
const COMPACT = [[1e12, 'T', 'trillion'], [1e9, 'B', 'billion'], [1e6, 'M', 'million'], [1e3, 'K', 'thousand']];
const NF = I.NumberFormat = mk('NumberFormat', function (l, o) {
  const style = o.style || 'decimal', cur = o.currency ? String(o.currency).toUpperCase() : undefined;
  if (style === 'currency' && !cur) throw new TypeError('Currency code is required with currency style.');
  const cd = style === 'currency' ? (CURDIG[cur] ?? 2) : 0;
  const notation = o.notation || 'standard';
  let minF = o.minimumFractionDigits, maxF = o.maximumFractionDigits;
  const dMin = style === 'currency' && notation !== 'compact' ? cd : 0, dMax = style === 'currency' && notation !== 'compact' ? Math.max(cd, minF ?? 0) : style === 'percent' ? Math.max(0, minF ?? 0) : Math.max(3, minF ?? 0);
  if (minF === undefined) minF = Math.min(dMin, maxF ?? dMin);
  if (maxF === undefined) maxF = Math.max(dMax, minF);
  if (minF > maxF) throw new RangeError('maximumFractionDigits value is out of range.');
  this._o = { style, currency: cur, currencyDisplay: o.currencyDisplay || 'symbol', currencySign: o.currencySign || 'standard', unit: o.unit,
    unitDisplay: o.unitDisplay || 'short', minimumIntegerDigits: o.minimumIntegerDigits || 1, minimumFractionDigits: minF, maximumFractionDigits: maxF,
    minimumSignificantDigits: o.minimumSignificantDigits, maximumSignificantDigits: o.maximumSignificantDigits,
    useGrouping: o.useGrouping === undefined ? (notation === 'compact' ? 'min2' : 'auto') : o.useGrouping, notation,
    compactDisplay: o.compactDisplay || 'short', signDisplay: o.signDisplay || 'auto', explicitFrac: o.minimumFractionDigits !== undefined || o.maximumFractionDigits !== undefined };
}, {
  formatToParts(x) {
    const o = this._o, P = [];
    if (typeof x === 'bigint') x = Number(x); else x = Number(x);
    if (o.style === 'percent' && isFinite(x)) { const s = plain(x), [i, f = ''] = s.split('.'), ff = f.padEnd(2, '0'); x = (x < 0 ? -1 : 1) * Number(i + ff.slice(0, 2) + '.' + (ff.slice(2) || '0')); }
    const neg = x < 0 || Object.is(x, -0);
    let a = Math.abs(x), suffix = null;
    if (o.notation === 'compact' && isFinite(a)) {
      for (let i = 0; i < COMPACT.length; i++) {
        const [v, s, lng] = COMPACT[i];
        if (a >= v) {
          let m = a / v;
          m = o.maximumSignificantDigits || o.explicitFrac ? m : (m < 100 ? roundSig(m, 2) : Math.round(m));
          if (o.explicitFrac && Number(fixed(m, o.maximumFractionDigits).join('.')) >= 1000) m = 1000;
          if (m >= 1000 && i > 0) { m = m / 1000; const [v2, s2, l2] = COMPACT[i - 1]; suffix = o.compactDisplay === 'long' ? ' ' + l2 : s2; }
          else suffix = o.compactDisplay === 'long' ? ' ' + lng : s;
          a = m; break;
        }
      }
      if (!suffix && !o.explicitFrac && !o.maximumSignificantDigits) a = a < 100 ? roundSig(a, 2) : Math.round(a);
    }
    let ip, fp;
    if (o.notation === 'scientific' || o.notation === 'engineering') {
      let e = a === 0 ? 0 : Math.floor(Math.log10(a)); if (o.notation === 'engineering') e -= ((e % 3) + 3) % 3;
      const m = a / Math.pow(10, e); [ip, fp] = fixed(m, Math.min(o.maximumFractionDigits, 3)); fp = fp.replace(/0+$/, '');
      suffix = 'E' + e;
    } else if (o.maximumSignificantDigits || o.minimumSignificantDigits) {
      const mx = o.maximumSignificantDigits || 21, mn = o.minimumSignificantDigits || 1;
      const r = roundSig(a, mx), mag = r === 0 ? 0 : Math.floor(Math.log10(r)) + 1;
      [ip, fp] = fixed(r, Math.max(0, mx - mag)); fp = fp.replace(/0+$/, '');
      const need = Math.max(0, mn - (r === 0 ? 1 : ip === '0' ? 0 : ip.length)); while (fp.length < need) fp += '0';
    } else if (o.notation === 'compact' && !o.explicitFrac) {
      const mag = a === 0 ? 1 : Math.floor(Math.log10(a)) + 1;
      [ip, fp] = fixed(a, Math.max(0, 2 - mag)); fp = fp.replace(/0+$/, '');
    } else {
      [ip, fp] = fixed(a, o.maximumFractionDigits);
      while (fp.length > o.minimumFractionDigits && fp.endsWith('0')) fp = fp.slice(0, -1);
    }
    while (ip.length < o.minimumIntegerDigits) ip = '0' + ip;
    const zero = Number(ip + '.' + (fp || '0')) === 0;
    const sd = o.signDisplay;
    let sign = '';
    if (sd === 'never') sign = '';
    else if (sd === 'always') sign = neg ? '-' : '+';
    else if (sd === 'exceptZero') sign = zero ? '' : neg ? '-' : '+';
    else if (sd === 'negative') sign = neg && !zero ? '-' : '';
    else sign = neg && !(zero && !Object.is(x, -0) && x > -0.5) ? '-' : '';
    if (sd === 'auto' && neg && zero && !Object.is(x, -0)) sign = '-';
    const acct = o.style === 'currency' && o.currencySign === 'accounting' && sign === '-';
    if (acct) P.push({ type: 'literal', value: '(' }); else if (sign) P.push({ type: sign === '-' ? 'minusSign' : 'plusSign', value: sign });
    let curPart = null;
    if (o.style === 'currency') {
      const c = o.currency, d = o.currencyDisplay;
      curPart = d === 'code' ? c : d === 'name' ? null : d === 'narrowSymbol' ? (NARROW[c] || CUR[c] || c) : (CUR[c] || c);
      if (curPart) { P.push({ type: 'currency', value: curPart }); if (/^[A-Z]{3}$/.test(curPart) || /^[A-Z]{2,}$/.test(curPart)) P.push({ type: 'literal', value: ' ' }); }
    }
    if (!isFinite(a)) P.push(isNaN(a) ? { type: 'nan', value: 'NaN' } : { type: 'infinity', value: '∞' });
    else {
      const useG = o.useGrouping === false || o.useGrouping === 'false' ? false : !(o.useGrouping === 'min2' && ip.length < 5);
      const gs = group(ip, useG).split(',');
      gs.forEach((s, i) => { if (i) P.push({ type: 'group', value: ',' }); P.push({ type: 'integer', value: s }); });
      if (fp) { P.push({ type: 'decimal', value: '.' }); P.push({ type: 'fraction', value: fp }); }
    }
    if (suffix) { if (suffix.startsWith('E')) { P.push({ type: 'exponentSeparator', value: 'E' }); P.push({ type: 'exponentInteger', value: suffix.slice(1) }); }
      else { if (suffix.startsWith(' ')) P.push({ type: 'literal', value: ' ' }); P.push({ type: 'compact', value: suffix.trim() }); } }
    if (o.style === 'percent') P.push({ type: 'percentSign', value: '%' });
    if (o.style === 'currency' && o.currencyDisplay === 'name') {
      const nm = CURNAME[o.currency] || [o.currency, o.currency]; P.push({ type: 'literal', value: ' ' }); P.push({ type: 'currency', value: Number(ip + '.' + (fp || 0)) === 1 ? nm[0] : nm[1] });
    }
    if (o.style === 'unit' && o.unit) {
      const us = String(o.unit).split('-per-'), u = UNITS[o.unit] || null;
      const one = Number(ip + '.' + (fp || 0)) === 1;
      let txt;
      if (u) txt = o.unitDisplay === 'long' ? (one ? u[1] : u[2]) : o.unitDisplay === 'narrow' ? u[3] : u[0];
      else if (us.length === 2) { const a1 = UNITS[us[0]], b1 = UNITS[us[1]]; txt = o.unitDisplay === 'long' ? ((a1 ? (one ? a1[1] : a1[2]) : us[0]) + ' per ' + (b1 ? b1[1] : us[1])) : ((a1 ? a1[0] : us[0]) + '/' + (b1 ? b1[0] : us[1])); }
      else txt = o.unit;
      const sp = o.unitDisplay === 'narrow' ? (/^(°|%|′|″)/.test(txt) || o.unit === 'percent' ? '' : '') : SPACE_UNIT(o.unit) ? ' ' : '';
      if (sp) P.push({ type: 'literal', value: sp });
      P.push({ type: 'unit', value: txt });
    }
    if (acct) P.push({ type: 'literal', value: ')' });
    return P;
  },
  format(x) { return this.formatToParts(x).map(p => p.value).join(''); },
  formatRange(a, b) { const x = this.format(a), y = this.format(b); return x === y ? '~' + x : x + '–' + y; },
  formatRangeToParts(a, b) { return [...this.formatToParts(a), { type: 'literal', value: '–', source: 'shared' }, ...this.formatToParts(b)]; },
  resolvedOptions() { const o = Object.assign({ locale: LOC, numberingSystem: 'latn' }, this._o); delete o.explicitFrac; for (const k in o) if (o[k] === undefined) delete o[k]; return o; },
});
// `format` is a bound getter in browsers (arr.map(nf.format) works)
for (const C of [NF]) { const f = C.prototype.format; Object.defineProperty(C.prototype, 'format', { get() { const b = f.bind(this); Object.defineProperty(this, 'format', { value: b, configurable: true }); return b; }, configurable: true }); }
// ---------- plurals ----------
I.PluralRules = mk('PluralRules', function (l, o) { this._t = o.type || 'cardinal'; this._nf = new NF(LOC, o); }, {
  select(n) {
    n = Number(n);
    if (this._t === 'ordinal') { const a = n % 10, b = n % 100; return a === 1 && b !== 11 ? 'one' : a === 2 && b !== 12 ? 'two' : a === 3 && b !== 13 ? 'few' : 'other'; }
    const s = this._nf.format(Math.abs(n)).replace(/,/g, '');
    return s === '1' ? 'one' : 'other';
  },
  selectRange(a, b) { return this.select(b); },
  resolvedOptions() { return { locale: LOC, type: this._t, pluralCategories: this._t === 'ordinal' ? ['few', 'one', 'two', 'other'] : ['one', 'other'], minimumIntegerDigits: 1, minimumFractionDigits: 0, maximumFractionDigits: 3 }; },
});
// ---------- dates ----------
const MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'];
const DAYS = ['Sunday', 'Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday'];
const localZone = () => { const off = -new Date().getTimezoneOffset(); return off === 0 ? 'UTC' : 'Etc/GMT' + (off > 0 ? '-' : '+') + Math.abs(off / 60); };
const zoneOffset = (tz, d) => {   // minutes east of UTC for the zone (UTC, Etc/GMT±h, ±hh:mm, else the machine's own)
  if (!tz) return -d.getTimezoneOffset();
  if (/^(utc|gmt|etc\/utc|etc\/gmt|z)$/i.test(tz)) return 0;
  let m = /^etc\/gmt([+-])(\d{1,2})$/i.exec(tz); if (m) return (m[1] === '+' ? -1 : 1) * m[2] * 60;
  m = /^([+-])(\d{2}):?(\d{2})$/.exec(tz); if (m) return (m[1] === '+' ? 1 : -1) * (m[2] * 60 + +m[3]);
  return -d.getTimezoneOffset();
};
const pad2 = n => String(n).padStart(2, '0');
const DTF = I.DateTimeFormat = mk('DateTimeFormat', function (l, o) {
  const has = ['weekday', 'era', 'year', 'month', 'day', 'dayPeriod', 'hour', 'minute', 'second', 'fractionalSecondDigits', 'timeZoneName'].some(k => o[k] !== undefined);
  const r = Object.assign({}, o);
  if (r.timeZone !== undefined) { const tz = String(r.timeZone); if (!/^[A-Za-z_+\-\/0-9:]+$/.test(tz)) throw new RangeError('Invalid time zone specified: ' + tz); r.timeZone = /^utc$/i.test(tz) ? 'UTC' : tz; }
  if (!has && !r.dateStyle && !r.timeStyle) { const d = this._defaults || 'date'; if (d !== 'time') { r.year = 'numeric'; r.month = 'numeric'; r.day = 'numeric'; } if (d !== 'date') { r.hour = 'numeric'; r.minute = '2-digit'; r.second = '2-digit'; } }
  if (r.hourCycle) r.hour12 = r.hourCycle === 'h12' || r.hourCycle === 'h11';
  if (r.hour12 === undefined) r.hour12 = true;
  this._o = r;
}, {
  formatToParts(d) {
    d = d === undefined ? new Date() : new Date(typeof d === 'object' ? +d : d);
    if (isNaN(+d)) throw new RangeError('Invalid time value');
    const o = this._o, P = [], lit = v => P.push({ type: 'literal', value: v });
    const off = zoneOffset(o.timeZone, d), u = new Date(+d + off * 60000);
    const Y = u.getUTCFullYear(), Mo = u.getUTCMonth(), D = u.getUTCDate(), wd = u.getUTCDay(), h = u.getUTCHours(), mi = u.getUTCMinutes(), se = u.getUTCSeconds(), ms = u.getUTCMilliseconds();
    let ds = o.dateStyle, ts = o.timeStyle;
    const f = Object.assign({}, o);
    if (ds) { if (ds === 'full') Object.assign(f, { weekday: 'long', month: 'long', day: 'numeric', year: 'numeric' }); else if (ds === 'long') Object.assign(f, { month: 'long', day: 'numeric', year: 'numeric' });
      else if (ds === 'medium') Object.assign(f, { month: 'short', day: 'numeric', year: 'numeric' }); else Object.assign(f, { month: 'numeric', day: 'numeric', year: '2-digit' }); }
    if (ts) { Object.assign(f, { hour: 'numeric', minute: '2-digit' }); if (ts !== 'short') f.second = '2-digit'; if (ts === 'full' || ts === 'long') f.timeZoneName = ts === 'full' ? 'long' : 'short'; }
    const yr = f.year === '2-digit' ? pad2(Y % 100) : String(Y);
    const hasDate = f.year || f.month || f.day || f.weekday, hasTime = f.hour || f.minute || f.second;
    if (hasDate) {
      const mText = f.month === 'long' ? MONTHS[Mo] : f.month === 'short' ? MONTHS[Mo].slice(0, 3) : f.month === 'narrow' ? MONTHS[Mo][0] : null;
      const wText = f.weekday === 'long' ? DAYS[wd] : f.weekday === 'short' ? DAYS[wd].slice(0, 3) : f.weekday === 'narrow' ? DAYS[wd][0] : null;
      const dd = f.day === '2-digit' ? pad2(D) : String(D);
      if (wText) { P.push({ type: 'weekday', value: wText }); if (f.month || f.day || f.year) lit(', '); }
      if (mText) {
        P.push({ type: 'month', value: mText });
        if (f.day) { lit(' '); P.push({ type: 'day', value: dd }); }
        if (f.year) { lit(f.day ? ', ' : ' '); P.push({ type: 'year', value: yr }); }
      } else if (f.month || f.day || f.year) {
        const mm = f.month === '2-digit' ? pad2(Mo + 1) : String(Mo + 1);
        const seq = []; if (f.month) seq.push(['month', mm]); if (f.day) seq.push(['day', dd]); if (f.year) seq.push(['year', yr]);
        seq.forEach(([t, v], i) => { if (i) lit('/'); P.push({ type: t, value: v }); });
      }
      if (f.era) { lit(' '); P.push({ type: 'era', value: Y > 0 ? (f.era === 'long' ? 'Anno Domini' : 'AD') : (f.era === 'long' ? 'Before Christ' : 'BC') }); }
    }
    if (hasTime) {
      if (hasDate) lit(ds && (ds === 'full' || ds === 'long') && ts ? ' at ' : ', ');
      const h12 = f.hour12 !== false && f.hourCycle !== 'h23' && f.hourCycle !== 'h24';
      if (f.hour) { let hh = h12 ? (h % 12 || 12) : h; hh = f.hour === '2-digit' || (!h12 && (f.minute)) ? pad2(hh) : String(hh); P.push({ type: 'hour', value: hh }); }
      if (f.minute) { if (f.hour) lit(':'); P.push({ type: 'minute', value: f.hour || f.minute === '2-digit' ? pad2(mi) : String(mi) }); }
      if (f.second) { if (f.hour || f.minute) lit(':'); P.push({ type: 'second', value: f.hour || f.minute || f.second === '2-digit' ? pad2(se) : String(se) }); }
      if (f.fractionalSecondDigits) { lit('.'); P.push({ type: 'fractionalSecond', value: String(ms).padStart(3, '0').slice(0, f.fractionalSecondDigits) }); }
      if (f.hour && h12) { lit(' '); P.push({ type: 'dayPeriod', value: h < 12 ? 'AM' : 'PM' }); }
    }
    if (f.timeZoneName) {
      lit(' ');
      const name = off === 0 ? (f.timeZoneName === 'long' ? 'Coordinated Universal Time' : 'UTC') : 'GMT' + (off > 0 ? '+' : '-') + Math.floor(Math.abs(off) / 60) + (Math.abs(off) % 60 ? ':' + pad2(Math.abs(off) % 60) : '');
      P.push({ type: 'timeZoneName', value: name });
    }
    return P;
  },
  format(d) { return this.formatToParts(d).map(p => p.value).join(''); },
  formatRange(a, b) { const x = this.format(a), y = this.format(b); return x === y ? x : x + ' – ' + y; },
  formatRangeToParts(a, b) { return [...this.formatToParts(a).map(p => Object.assign(p, { source: 'startRange' })), { type: 'literal', value: ' – ', source: 'shared' }, ...this.formatToParts(b).map(p => Object.assign(p, { source: 'endRange' }))]; },
  resolvedOptions() {
    const o = Object.assign({ locale: LOC, calendar: 'gregory', numberingSystem: 'latn', timeZone: this._o.timeZone || localZone() }, this._o);
    if (o.hour) o.hourCycle = o.hour12 ? 'h12' : 'h23'; else delete o.hour12;
    for (const k in o) if (o[k] === undefined) delete o[k];
    return o;
  },
});
{ const f = DTF.prototype.format; Object.defineProperty(DTF.prototype, 'format', { get() { const b = f.bind(this); Object.defineProperty(this, 'format', { value: b, configurable: true }); return b; }, configurable: true }); }
// Date / Number locale methods go through these
const fmtDate = (d, kind, o) => {
  const opts = Object.assign({}, o || {});
  const has = ['weekday', 'era', 'year', 'month', 'day', 'hour', 'minute', 'second', 'timeZoneName', 'dateStyle', 'timeStyle'].some(k => opts[k] !== undefined);
  if (!has) { if (kind !== 'time') Object.assign(opts, { year: 'numeric', month: 'numeric', day: 'numeric' }); if (kind !== 'date') Object.assign(opts, { hour: 'numeric', minute: '2-digit', second: '2-digit' }); }
  return new DTF(LOC, opts).format(d);
};
Date.prototype.toLocaleString = function (l, o) { return isNaN(+this) ? 'Invalid Date' : fmtDate(this, 'both', o); };
Date.prototype.toLocaleDateString = function (l, o) { return isNaN(+this) ? 'Invalid Date' : fmtDate(this, 'date', o); };
Date.prototype.toLocaleTimeString = function (l, o) { return isNaN(+this) ? 'Invalid Date' : fmtDate(this, 'time', o); };
Number.prototype.toLocaleString = function (l, o) { return new NF(LOC, o).format(Number(this)); };
if (typeof BigInt === 'function') BigInt.prototype.toLocaleString = function (l, o) { return new NF(LOC, o).format(this); };
// ---------- relative time ----------
const RU = { year: ['year', 'yr.'], quarter: ['quarter', 'qtr.'], month: ['month', 'mo.'], week: ['week', 'wk.'], day: ['day', 'day'], hour: ['hour', 'hr.'], minute: ['minute', 'min.'], second: ['second', 'sec.'] };
const RAUTO = { year: ['last year', 'this year', 'next year'], quarter: ['last quarter', 'this quarter', 'next quarter'], month: ['last month', 'this month', 'next month'],
  week: ['last week', 'this week', 'next week'], day: ['yesterday', 'today', 'tomorrow'], hour: [null, 'this hour', null], minute: [null, 'this minute', null], second: [null, 'now', null] };
I.RelativeTimeFormat = mk('RelativeTimeFormat', function (l, o) { this._o = { style: o.style || 'long', numeric: o.numeric || 'always' }; }, {
  formatToParts(v, unit) {
    v = Number(v); let u = String(unit).replace(/s$/, '');
    if (!RU[u]) throw new RangeError('Invalid unit argument for format() \'' + unit + '\'');
    if (this._o.numeric === 'auto' && (v === -1 || v === 0 || v === 1) && !Object.is(v, -0)) { const t = RAUTO[u][v + 1]; if (t) return [{ type: 'literal', value: t }]; }
    if (this._o.numeric === 'auto' && Object.is(v, -0) && RAUTO[u][1]) return [{ type: 'literal', value: RAUTO[u][1] }];
    const a = Math.abs(v), num = new NF(LOC).format(a), short = this._o.style !== 'long';
    const word = short ? (u === 'day' && a !== 1 ? 'days' : RU[u][1]) : RU[u][0] + (a === 1 ? '' : 's');
    const past = v < 0 || Object.is(v, -0);
    const parts = [{ type: 'integer', value: num, unit: u }];
    return past ? [...parts, { type: 'literal', value: ' ' + word + ' ago' }] : [{ type: 'literal', value: 'in ' }, ...parts, { type: 'literal', value: ' ' + word }];
  },
  format(v, unit) { return this.formatToParts(v, unit).map(p => p.value).join(''); },
  resolvedOptions() { return Object.assign({ locale: LOC, numberingSystem: 'latn' }, this._o); },
});
// ---------- lists ----------
I.ListFormat = mk('ListFormat', function (l, o) { this._o = { type: o.type || 'conjunction', style: o.style || 'long' }; }, {
  formatToParts(list) {
    const a = [...list].map(String), { type, style } = this._o, P = [];
    const last = type === 'disjunction' ? ' or ' : type === 'unit' ? (style === 'narrow' ? ' ' : ', ') : style === 'long' ? ' and ' : style === 'short' ? ' & ' : ', ';
    a.forEach((s, i) => {
      if (i) P.push({ type: 'literal', value: i < a.length - 1 ? (type === 'unit' && style === 'narrow' ? ' ' : ', ') : (a.length > 2 && type !== 'unit' && style !== 'narrow' ? ',' : '') + (a.length > 2 && type === 'conjunction' && style === 'narrow' ? ', ' : last) });
      P.push({ type: 'element', value: s });
    });
    return P;
  },
  format(list) { return this.formatToParts(list).map(p => p.value).join(''); },
  resolvedOptions() { return Object.assign({ locale: LOC }, this._o); },
});
// ---------- collation ----------
const strip = s => s.normalize('NFD').replace(/[̀-ͯ]/g, '');
const numCmp = (a, b) => {
  const re = /(\d+|\D+)/g, x = a.match(re) || [], y = b.match(re) || [];
  for (let i = 0; i < Math.min(x.length, y.length); i++) {
    const p = x[i], q = y[i];
    if (/^\d/.test(p) && /^\d/.test(q)) { const d = Number(p) - Number(q); if (d) return d < 0 ? -1 : 1; }
    else if (p !== q) return p < q ? -1 : 1;
  }
  return x.length - y.length < 0 ? -1 : x.length > y.length ? 1 : 0;
};
I.Collator = mk('Collator', function (l, o) { this._o = { usage: o.usage || 'sort', sensitivity: o.sensitivity || 'variant', ignorePunctuation: !!o.ignorePunctuation, numeric: !!o.numeric, caseFirst: o.caseFirst || 'false' }; }, {
  compare(a, b) {
    a = String(a); b = String(b);
    const o = this._o;
    if (o.ignorePunctuation) { a = a.replace(/[\p{P}\s]/gu, ''); b = b.replace(/[\p{P}\s]/gu, ''); }
    const base = s => strip(s).toLowerCase();
    const c1 = o.numeric ? numCmp(base(a), base(b)) : (base(a) < base(b) ? -1 : base(a) > base(b) ? 1 : 0);
    if (c1 || o.sensitivity === 'base') return c1;
    const c2 = strip(a) === strip(b) ? 0 : 0;
    if (o.sensitivity !== 'case') { const x = a.toLowerCase(), y = b.toLowerCase(); if (x !== y && strip(x) === strip(y)) return x < y ? -1 : 1; }
    if (o.sensitivity === 'accent') return c2;
    if (a === b) return 0;
    // lower case sorts first (ICU default for en)
    for (let i = 0; i < Math.min(a.length, b.length); i++) if (a[i] !== b[i]) { const la = a[i] === a[i].toLowerCase(), lb = b[i] === b[i].toLowerCase(); if (la !== lb) return (o.caseFirst === 'upper' ? lb : la) ? -1 : 1; return a[i] < b[i] ? -1 : 1; }
    return a.length < b.length ? -1 : 1;
  },
  resolvedOptions() { return Object.assign({ locale: LOC, collation: 'default' }, this._o); },
});
{ const f = I.Collator.prototype.compare; Object.defineProperty(I.Collator.prototype, 'compare', { get() { const b = f.bind(this); Object.defineProperty(this, 'compare', { value: b, configurable: true }); return b; }, configurable: true }); }
String.prototype.localeCompare = function (b, l, o) { return new I.Collator(l, o).compare(String(this), b); };
// ---------- display names ----------
const REGION = { US: 'United States', GB: 'United Kingdom', CA: 'Canada', AU: 'Australia', DE: 'Germany', FR: 'France', ES: 'Spain', IT: 'Italy', JP: 'Japan',
  CN: 'China', IN: 'India', BR: 'Brazil', MX: 'Mexico', RU: 'Russia', KR: 'South Korea', NL: 'Netherlands', SE: 'Sweden', CH: 'Switzerland', IE: 'Ireland', NZ: 'New Zealand' };
const LANG = { en: 'English', es: 'Spanish', fr: 'French', de: 'German', it: 'Italian', pt: 'Portuguese', ja: 'Japanese', zh: 'Chinese', ko: 'Korean', ru: 'Russian',
  ar: 'Arabic', hi: 'Hindi', nl: 'Dutch', sv: 'Swedish', pl: 'Polish', tr: 'Turkish', he: 'Hebrew', id: 'Indonesian', vi: 'Vietnamese', th: 'Thai', uk: 'Ukrainian',
  'en-US': 'American English', 'en-GB': 'British English', 'pt-BR': 'Brazilian Portuguese', 'es-419': 'Latin American Spanish', 'zh-Hans': 'Simplified Chinese', 'zh-Hant': 'Traditional Chinese' };
I.DisplayNames = mk('DisplayNames', function (l, o) { if (!o.type) throw new TypeError('Required option "type" is missing'); this._o = { type: o.type, style: o.style || 'long', fallback: o.fallback || 'code' }; }, {
  of(c) {
    c = String(c); const t = this._o.type;
    const r = t === 'region' ? REGION[c.toUpperCase()] : t === 'language' ? (LANG[c] || LANG[c.split('-')[0]]) : t === 'currency' ? (CURNAME[c.toUpperCase()] || [])[0] : t === 'script' ? ({ Latn: 'Latin', Cyrl: 'Cyrillic', Arab: 'Arabic', Hans: 'Simplified Han', Hant: 'Traditional Han' })[c] : undefined;
    return r ? (t === 'currency' ? r.replace(/\b\w/g, m => m.toUpperCase()) : r) : (this._o.fallback === 'none' ? undefined : c);
  },
  resolvedOptions() { return Object.assign({ locale: LOC }, this._o); },
});
I.getCanonicalLocales = l => locs(l);
I.supportedValuesOf = k => k === 'timeZone' ? ['UTC'] : k === 'currency' ? Object.keys(CUR) : k === 'unit' ? Object.keys(UNITS) : k === 'calendar' ? ['gregory'] : k === 'numberingSystem' ? ['latn'] : [];
}
if (!g.Intl.Locale) {
  const RTL = /^(ar|he|iw|fa|ur|yi|ps|sd|ug|dv|ckb)$/;
  g.Intl.Locale = class Locale {
    constructor(tag, o) {
      const p = String(tag || 'en').replace(/_/g, '-').split('-');
      this.language = (p[0] || 'en').toLowerCase();
      this.script = p.find((x, i) => i && x.length === 4 && /^[a-z]+$/i.test(x));
      if (this.script) this.script = this.script[0].toUpperCase() + this.script.slice(1).toLowerCase();
      this.region = p.find((x, i) => i && (/^[a-z]{2}$/i.test(x) || /^\d{3}$/.test(x)));
      if (this.region) this.region = this.region.toUpperCase();
      Object.assign(this, o || {});
      this.baseName = [this.language, this.script, this.region].filter(Boolean).join('-');
      const dir = RTL.test(this.language) ? 'rtl' : 'ltr';
      this.textInfo = { direction: dir };
      this.calendar = this.calendar || undefined; this.numberingSystem = this.numberingSystem || undefined;
    }
    getTextInfo() { return this.textInfo; }
    getWeekInfo() { return { firstDay: 7, weekend: [6, 7], minimalDays: 1 }; }
    getCalendars() { return ['gregory']; } getHourCycles() { return ['h12']; } getTimeZones() { return ['UTC']; }
    maximize() { return this; } minimize() { return new g.Intl.Locale(this.language); }
    toString() { return this.baseName; }
  };
}
if (!g.Intl.Segmenter) {
  g.Intl.Segmenter = class Segmenter {
    constructor(l, o) { this.g = (o && o.granularity) || 'grapheme'; }
    segment(s) {
      s = String(s); const out = [];
      if (this.g === 'grapheme') { let i = 0; for (const ch of s) { out.push({ segment: ch, index: i, input: s }); i += ch.length; } }
      else { const re = this.g === 'word' ? /\w+|\s+|[^\w\s]/g : /[^.!?]+[.!?]*\s*/g; let m; while ((m = re.exec(s))) out.push({ segment: m[0], index: m.index, input: s, isWordLike: this.g === 'word' ? /\w/.test(m[0]) : undefined }); }
      out.containing = i => out.find(x => i >= x.index && i < x.index + x.segment.length);
      return out;
    }
  };
}
for (const k of ['DateTimeFormat', 'NumberFormat', 'PluralRules', 'Collator', 'RelativeTimeFormat', 'ListFormat', 'DisplayNames', 'Segmenter', 'Locale'])
  if (typeof g.Intl[k] === 'function' && !g.Intl[k].supportedLocalesOf) try { g.Intl[k].supportedLocalesOf = l => (Array.isArray(l) ? l : l ? [l] : []).map(String); } catch (e) {}
if (!g.Intl.getCanonicalLocales) g.Intl.getCanonicalLocales = l => (Array.isArray(l) ? l : l ? [l] : []).map(String);
// ---- Web Workers: a realm of their own (W.workerCreate), on the page's thread ----
{
// Structured clone that works across realms: types are told apart by their tag, not instanceof, and
// the copy is made of the realm running it (the worker gets worker objects, the page page objects).
const mkClone = function () { return function clone(v) {
  const G = globalThis, seen = new Map(), tag = x => Object.prototype.toString.call(x).slice(8, -1);
  const bad = what => { throw new (G.DOMException || Error)((what || 'value') + ' could not be cloned', 'DataCloneError'); };
  const cl = x => {
    if (x === null || typeof x !== 'object') { if (typeof x === 'function' || typeof x === 'symbol') bad(typeof x === 'function' ? 'function ' + (x.name || '') : 'symbol'); return x; }
    if (seen.has(x)) return seen.get(x);
    const t = tag(x); let r;
    if (G.Blob && x instanceof G.Blob) r = x;
    else if (t === 'Date') r = new Date(+x);
    else if (t === 'RegExp') r = new RegExp(x.source, x.flags);
    else if (t === 'ArrayBuffer') { r = new ArrayBuffer(x.byteLength); new Uint8Array(r).set(new Uint8Array(x)); }
    else if (t === 'SharedArrayBuffer' || t === 'MessagePort' || t === 'ImageBitmap' || t === 'OffscreenCanvas') r = x;
    else if (t === 'DataView') r = new DataView(cl(x.buffer), x.byteOffset, x.byteLength);
    else if (ArrayBuffer.isView(x)) { const C = G[t] || Uint8Array; r = new C(cl(x.buffer), x.byteOffset, x.length); }
    else if (t === 'Map') { r = new Map(); seen.set(x, r); for (const [k, val] of x) r.set(cl(k), cl(val)); return r; }
    else if (t === 'Set') { r = new Set(); seen.set(x, r); for (const val of x) r.add(cl(val)); return r; }
    else if (t === 'Error') { r = new (G[x.name] || Error)(x.message); if (x.stack) r.stack = x.stack; }
    else if (t === 'Boolean' || t === 'Number' || t === 'String' || t === 'BigInt') r = Object(x.valueOf());
    else if (t === 'Array') { r = new Array(x.length); seen.set(x, r); for (let i = 0; i < x.length; i++) if (i in x) r[i] = cl(x[i]); return r; }
    else if (x.nodeType !== undefined) bad('a DOM node');
    else { r = {}; seen.set(x, r); for (const k of Object.keys(x)) { try { r[k] = cl(x[k]); } catch (e) { if (e && e.name === 'DataCloneError' && !/ in /.test(e.message)) bad(e.message.replace(/ could not be cloned$/, '') + ' in ' + t + (x.constructor && x.constructor.name ? '(' + x.constructor.name + ')' : '') + '.' + k); throw e; } } return r; }
    seen.set(x, r); return r;
  };
  return cl(v);
}; };
const pageClone = mkClone();
const CLONE_SRC = 'self.__clone = (' + mkClone.toString() + ')(); self.structuredClone = (v) => self.__clone(v);';
const BORROW = ['setTimeout', 'clearTimeout', 'setInterval', 'clearInterval', 'queueMicrotask', 'fetch', 'Request', 'Response', 'Headers',
  'URL', 'URLSearchParams', 'TextEncoder', 'TextDecoder', 'TextEncoderStream', 'TextDecoderStream', 'Blob', 'File', 'FileReader', 'FormData',
  'crypto', 'Crypto', 'CryptoKey', 'SubtleCrypto', 'performance', 'console', 'atob', 'btoa', 'Intl', 'AbortController', 'AbortSignal',
  'Event', 'EventTarget', 'CustomEvent', 'ErrorEvent', 'MessageEvent', 'MessageChannel', 'MessagePort', 'BroadcastChannel', 'PromiseRejectionEvent',
  'ReadableStream', 'ReadableStreamDefaultReader', 'WritableStream', 'TransformStream', 'ByteLengthQueuingStrategy', 'CountQueuingStrategy',
  'CompressionStream', 'DecompressionStream', 'XMLHttpRequest', 'WebSocket', 'EventSource', 'indexedDB', 'IDBKeyRange', 'caches',
  'DOMException', 'navigator', 'Worker', 'reportError', 'ImageData', 'createImageBitmap', 'OffscreenCanvas', 'WebAssembly',
  'origin', 'isSecureContext', 'crossOriginIsolated', 'requestAnimationFrame', 'cancelAnimationFrame', 'Notification'];
const decodeData = u => {
  const c = u.indexOf(','); if (c < 0) return null;
  const meta = u.slice(5, c), body = u.slice(c + 1);
  try { return /;base64$/i.test(meta) ? W.utf8Decode(Uint8Array.from(atob(body), ch => ch.charCodeAt(0))) : decodeURIComponent(body); } catch (e) { return null; }
};
const srcOf = url => {
  if (url.startsWith('blob:')) { const o = objUrls.get(url); return o && o._b ? W.utf8Decode(o._b) : null; }
  if (url.startsWith('data:')) return decodeData(url);
  return W.fetchText(url);
};
const fireW = (obj, ls, ev) => {
  const h = obj['on' + ev.type];
  const list = (ls[ev.type] || []).slice();
  if (typeof h === 'function') list.unshift(h);
  for (const f of list) try { typeof f === 'function' ? f.call(obj, ev) : f && f.handleEvent && f.handleEvent(ev); } catch (e) { report(e); }
};
const msgEvent = (data, target) => { const ev = new g.MessageEvent('message', { data, origin: loc.origin, lastEventId: '', ports: [] }); ev.target = ev.currentTarget = target; return ev; };
class Worker {
  constructor(url, opts) {
    opts = opts || {};
    url = String(url && url.href ? url.href : url);
    const abs = /^(blob:|data:)/.test(url) ? url : new URL(url, loc.href).href;
    this._l = Object.create(null); this.onmessage = this.onerror = this.onmessageerror = null;
    this._q = []; this._ready = false; this._dead = false;
    const wg = this._wg = W.workerCreate();
    if (!wg) { g.setTimeout(() => this._err(new Error('Too many workers')), 0); this._dead = true; return; }
    for (const k of BORROW) if (k in g) try { wg[k] = g[k]; } catch (e) {}
    try {   // locale formatting in the worker's own Date / Number / String go through the page's Intl
      for (const k of ['toLocaleString', 'toLocaleDateString', 'toLocaleTimeString']) wg.Date.prototype[k] = Date.prototype[k];
      wg.Number.prototype.toLocaleString = Number.prototype.toLocaleString;
      wg.String.prototype.localeCompare = String.prototype.localeCompare;
    } catch (e) {}
    const wl = { href: abs, toString() { return abs; } };
    try { const u = new URL(abs); Object.assign(wl, { origin: u.origin, protocol: u.protocol, host: u.host, hostname: u.hostname, port: u.port, pathname: u.pathname, search: u.search, hash: u.hash }); } catch (e) {}
    wg.location = wl; wg.self = wg; wg.name = opts.name || '';
    const ls = this._ls = Object.create(null);
    wg.addEventListener = (t, f) => { if (f) (ls[t] || (ls[t] = [])).push(f); };
    wg.removeEventListener = (t, f) => { const a = ls[t]; if (a) { const i = a.indexOf(f); if (i >= 0) a.splice(i, 1); } };
    wg.dispatchEvent = ev => { fireW(wg, ls, ev); return true; };
    wg.onmessage = null; wg.onerror = null; wg.onmessageerror = null;
    wg.postMessage = d => { if (this._dead) return; const c = pageClone(d); g.setTimeout(() => this._toPage(c), 0); };
    wg.close = () => this.terminate();
    wg.importScripts = (...us) => {
      for (const u of us) {
        const a = new URL(String(u), abs).href, s = srcOf(a);
        if (s == null) throw new g.DOMException('Failed to load ' + a, 'NetworkError');
        W.workerEval(wg, s, a, false);
      }
    };
    W.workerEval(wg, CLONE_SRC, '<worker-setup>', false);
    g.setTimeout(() => {
      if (this._dead) return;
      const src = srcOf(abs);
      if (src == null) { this._err(new Error('Failed to load worker script ' + abs)); return; }
      const ok = W.workerEval(wg, src, abs, opts.type === 'module');
      this._ready = true;
      for (const m of this._q.splice(0)) this._toWorker(m);
      if (!ok) this._err(new Error('Worker script failed: ' + abs));
    }, 0);
  }
  postMessage(d) {
    if (this._dead) return;
    const c = this._wg.__clone ? this._wg.__clone(d) : pageClone(d);
    if (!this._ready) this._q.push(c); else g.setTimeout(() => this._toWorker(c), 0);
  }
  _toWorker(c) { if (!this._dead) fireW(this._wg, this._ls, msgEvent(c, this._wg)); }
  _toPage(c) { if (!this._dead) fireW(this, this._l, msgEvent(c, this)); }
  _err(e) {
    const ev = new g.ErrorEvent('error', { message: String((e && e.message) || e), error: e, filename: '', lineno: 0, colno: 0 });
    ev.target = ev.currentTarget = this; fireW(this, this._l, ev); console.error(String(e));
  }
  addEventListener(t, f) { if (f) (this._l[t] || (this._l[t] = [])).push(f); }
  removeEventListener(t, f) { const a = this._l[t]; if (a) { const i = a.indexOf(f); if (i >= 0) a.splice(i, 1); } }
  dispatchEvent(ev) { fireW(this, this._l, ev); return !ev.defaultPrevented; }
  terminate() { if (this._dead) return; this._dead = true; W.workerFree(this._wg); }
}
g.Worker = Worker;
// SharedWorker: one shared realm per URL, reached through a port
const shared = new Map();
g.SharedWorker = class SharedWorker {
  constructor(url, opts) {
    const key = String(url && url.href ? url.href : url) + '#' + ((opts && (opts.name || (typeof opts === 'string' ? opts : ''))) || '');
    let w = shared.get(key);
    if (!w) { w = new Worker(url, typeof opts === 'object' ? opts : {}); shared.set(key, w); }
    const port = this.port = { onmessage: null, _l: Object.create(null), start() {}, close() {},
      postMessage: d => w.postMessage(d), addEventListener: (t, f) => w.addEventListener(t, f), removeEventListener: (t, f) => w.removeEventListener(t, f) };
    w.addEventListener('message', e => { if (typeof port.onmessage === 'function') port.onmessage(e); });
    g.setTimeout(() => { const ev = msgEvent(null, w._wg); ev.type = 'connect'; ev.ports = [{ postMessage: d => w._wg.postMessage(d), start() {}, addEventListener: (t, f) => w._wg.addEventListener(t, f), set onmessage(f) { w._wg.onmessage = f; } }]; fireW(w._wg, w._ls, ev); }, 0);
  }
};
}
// A getter with no setter on the shared node prototype must not make an assignment throw: a
// component's own property of the same name (Polymer sets 'labels', 'part', ...) lands on the element.
for (const k of Object.getOwnPropertyNames(P)) {
  const d = Object.getOwnPropertyDescriptor(P, k);
  if (d && d.get && !d.set && d.configurable)
    Object.defineProperty(P, k, { get: d.get, set(v) { Object.defineProperty(this, k, { value: v, writable: true, configurable: true, enumerable: true }); }, configurable: true, enumerable: d.enumerable });
}
})();
