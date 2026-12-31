#pragma once

// The page inside EditorView. Mail is written on white: that is how others will see it.
inline constexpr wchar_t kEditorStyle[] = LR"css(
html{background:#fff;color:#111}
body{margin:0;font:11pt/1.5 'Segoe UI',Arial,sans-serif}
#text{min-height:calc(100vh - 48px);padding:24px 30px;outline:none;overflow-wrap:anywhere}
#text.plain{white-space:pre-wrap;font:11pt/1.55 'Cascadia Mono',Consolas,monospace}
#text p{margin:0}
#text table[data-grid] td{min-width:50px}
#text img{max-width:100%}
::selection{background:#d7ff3e;color:#000}
#people{position:fixed;background:#111;color:#eee;font:13px 'Segoe UI';border:1px solid #d7ff3e;min-width:220px}
#people div{padding:7px 12px;cursor:pointer}
#people .on{background:#d7ff3e;color:#000}
)css";

// In pieces: the compiler limits the length of one literal.
inline constexpr wchar_t kEditorScript[] = LR"js(
'use strict';
const text = document.getElementById('text'), people = document.getElementById('people');
const post = (message) => chrome.webview.postMessage(JSON.stringify(message));
const MAX_FILE = 50 * 1024 * 1024;
let plain = false, images = false, range = null, timer = 0, mention = null, found = [], picked = 0;

// ---- Cleaning: whatever comes from outside loses everything that can act ----
const DROP = 'script,style,iframe,frame,frameset,object,embed,applet,form,input,button,select,textarea,link,meta,base,title,svg,math,template,noscript,audio,video,source,portal,dialog';
const KEEP = new Set(['href','src','alt','title','style','class','width','height','align','valign','bgcolor','color','face','size','border','cellpadding','cellspacing','colspan','rowspan','dir','lang','type','start','cite','background','data-signature','data-quote','data-grid','name','id']);

function inlineStyles(page) {
  for (const sheet of page.querySelectorAll('style')) {
    const css = new CSSStyleSheet();
    try { css.replaceSync(sheet.textContent); } catch { continue; }
    for (const rule of css.cssRules) {
      if (!(rule instanceof CSSStyleRule)) continue;
      let hits = [];
      try { hits = page.querySelectorAll(rule.selectorText); } catch { continue; }
      for (const node of hits) node.setAttribute('style', rule.style.cssText + ';' + (node.getAttribute('style') || ''));
    }
  }
}

function clean(html) {
  const page = new DOMParser().parseFromString(html, 'text/html');
  inlineStyles(page);
  page.querySelectorAll(DROP).forEach((node) => node.remove());
  const walk = document.createTreeWalker(page, NodeFilter.SHOW_COMMENT), comments = [];
  while (walk.nextNode()) comments.push(walk.currentNode);
  comments.forEach((node) => node.remove());
  for (const node of page.body.querySelectorAll('*')) {
    for (const {name, value} of [...node.attributes]) {
      const low = name.toLowerCase();
      if (!KEEP.has(low)) node.removeAttribute(name);
      else if (low === 'href' && !/^\s*(https?:|mailto:|tel:)/i.test(value)) node.removeAttribute(name);
      else if ((low === 'src' || low === 'background') && !/^data:image\/(png|jpe?g|gif|webp|bmp);/i.test(value) && !(images && /^https?:/i.test(value))) {
        if (low === 'src' && node.tagName === 'IMG') node.remove(); else node.removeAttribute(name);
      }
    }
    if (node.style.position) node.style.position = '';
    const css = node.getAttribute('style');
    if (css && /url\(|expression|@import/i.test(css)) node.setAttribute('style', css.replace(/[^;]*(url\(|expression|@import)[^;]*;?/gi, ''));
  }
  const result = document.createDocumentFragment();
  if (page.body.getAttribute('style')) {
    const box = document.createElement('div');
    box.setAttribute('style', page.body.getAttribute('style').replace(/[^;]*(url\(|position|expression)[^;]*;?/gi, ''));
    box.append(...page.body.childNodes);
    result.append(box);
  } else result.append(...page.body.childNodes);
  return result;
}
const asHtml = (nodes) => { const box = document.createElement('div'); box.append(nodes); return box.innerHTML; };
const escape = (value) => value.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');

)js" LR"js(
// ---- Telling the app ----
function report() {
  clearTimeout(timer); timer = 0;
  post({type: 'change', html: plain ? '' : text.innerHTML, text: text.innerText.replace(/\u00a0/g, ' '), own: ownText()});
}
const changed = () => { clearTimeout(timer); timer = setTimeout(report, 500); };
// What was typed here, without quote and signature: the check for a forgotten attachment looks at this.
function ownText() {
  const copy = text.cloneNode(true);
  copy.querySelectorAll('[data-quote],[data-signature]').forEach((node) => node.remove());
  return copy.textContent.slice(0, 20000);
}
function state() {
  const on = (name) => { try { return document.queryCommandState(name); } catch { return false; } };
  const node = getSelection().anchorNode, element = node && (node.nodeType === 1 ? node : node.parentElement);
  const style = element && getComputedStyle(element);
  post({type: 'state', bold: on('bold'), italic: on('italic'), underline: on('underline'), strike: on('strikeThrough'),
    bullets: on('insertUnorderedList'), numbers: on('insertOrderedList'),
    font: style ? style.fontFamily.split(',')[0].replace(/"/g, '') : '', size: style ? Math.round(parseFloat(style.fontSize) * 0.75) : 11,
    link: element?.closest('a')?.getAttribute('href') || '', table: !!element?.closest('td,th')});
}

)js" LR"js(
// ---- Commands from the app ----
const run = (name, value) => document.execCommand(name, false, value);
function restore() {
  text.focus();
  if (range && text.contains(range.commonAncestorContainer)) { const now = getSelection(); now.removeAllRanges(); now.addRange(range); }
}
function setSize(points) {
  run('styleWithCSS', false); run('fontSize', '7');
  for (const font of text.querySelectorAll('font[size="7"]')) { font.removeAttribute('size'); font.style.fontSize = points + 'pt'; }
}
function table(rows, columns) {
  const cell = '<td style="border:1px solid #999;padding:4px 8px"><br></td>';
  run('insertHTML', '<table data-grid="1" style="border-collapse:collapse">' + ('<tr>' + cell.repeat(columns) + '</tr>').repeat(rows) + '</table><p><br></p>');
}
function editTable(what) {
  const node = getSelection().anchorNode, cell = (node?.nodeType === 1 ? node : node?.parentElement)?.closest('td,th');
  if (!cell) return;
  const row = cell.parentElement, grid = cell.closest('table'), at = cell.cellIndex;
  const empty = (from) => { const next = from.cloneNode(false); next.innerHTML = '<br>'; return next; };
  if (what === 'addRow') { const next = row.cloneNode(false); [...row.cells].forEach((c) => next.append(empty(c))); row.after(next); }
  if (what === 'addColumn') [...grid.rows].forEach((r) => r.cells[at]?.after(empty(r.cells[at])));
  if (what === 'dropRow') row.remove();
  if (what === 'dropColumn') [...grid.rows].forEach((r) => r.cells[at]?.remove());
  if (what === 'dropTable' || !grid.rows.length || !grid.rows[0].cells.length) grid.remove();
}
function setSignature(html) {
  let place = text.querySelector('[data-signature]');
  if (!html) { place?.remove(); return; }
  if (!place) {
    place = document.createElement('div');
    place.setAttribute('data-signature', '1');
    const quote = text.querySelector('[data-quote]');
    if (quote) quote.before(place); else text.append(place);
  }
  place.replaceChildren(clean(html));
}
const commands = {
  open(message) {
    images = message.images; plain = message.plain;
    text.className = plain ? 'plain' : '';
    text.contentEditable = plain ? 'plaintext-only' : 'true';
    text.spellcheck = message.spelling; document.documentElement.lang = message.lang;
    if (plain) text.textContent = message.text; else text.replaceChildren(clean(message.html));
    run('defaultParagraphSeparator', 'div');
    if (message.focus) { text.focus(); getSelection().collapse(text, 0); }
    report(); state();
  },
  run(message) { restore(); run('styleWithCSS', true); run(message.name, message.value); },
  size(message) { restore(); setSize(message.value); },
  html(message) { restore(); if (plain) run('insertText', message.text); else run('insertHTML', asHtml(clean(message.html))); },
  text(message) { restore(); run('insertText', message.value); },
  link(message) {
    restore();
    if (!/^(https?:|mailto:|tel:)/i.test(message.value)) return;
    if (getSelection().isCollapsed) run('insertHTML', '<a href="' + escape(message.value) + '">' + escape(message.value) + '</a>');
    else run('createLink', message.value);
  },
  table(message) { restore(); table(message.rows, message.columns); },
  editTable(message) { restore(); editTable(message.name); },
  signature(message) { if (!plain) setSignature(message.html); },
  plain(message) { const was = text.innerText; plain = message.on; commands.open({images, plain, text: was, html: '<div>' + escape(was).replace(/\n/g, '<br>') + '</div>', spelling: text.spellcheck, lang: document.documentElement.lang}); },
  report,
  people(message) { if (mention && message.text === mention.text) showPeople(message.people); },
};
chrome.webview.addEventListener('message', ({data}) => {
  const command = Object.hasOwn(commands, data.type) ? commands[data.type] : null;
  if (!command) return;
  command(data);
  if (data.type !== 'open' && data.type !== 'report' && data.type !== 'people') { changed(); state(); }
});

)js" LR"js(
// ---- Files ----
function read(file, use) { const reader = new FileReader(); reader.onload = () => use(reader.result); reader.readAsDataURL(file); }
function take(files) {
  for (const file of files) {
    if (file.size > MAX_FILE) { post({type: 'tooLarge', name: file.name}); continue; }
    read(file, (url) => {
      if (!plain && /^data:image\/(png|jpeg|gif|webp|bmp);/.test(url)) { restore(); run('insertHTML', '<img src="' + url + '" alt="' + escape(file.name) + '">'); changed(); }
      else post({type: 'file', name: file.name || 'file', mime: file.type || 'application/octet-stream', data: url.slice(url.indexOf(',') + 1)});
    });
  }
}
text.addEventListener('paste', (event) => {
  const data = event.clipboardData, html = data.getData('text/html');
  if (data.files.length && !html) { event.preventDefault(); take(data.files); }
  else if (html && !plain) { event.preventDefault(); run('insertHTML', asHtml(clean(html))); }
});
document.addEventListener('dragover', (event) => event.preventDefault());
document.addEventListener('drop', (event) => {
  const data = event.dataTransfer;
  if (!data.files.length && !data.getData('text/html')) return;
  event.preventDefault();
  if (data.files.length) return take(data.files);
  const at = document.caretRangeFromPoint(event.clientX, event.clientY);
  if (at) { getSelection().removeAllRanges(); getSelection().addRange(at); }
  run('insertHTML', asHtml(clean(data.getData('text/html'))));
});

)js" LR"js(
// ---- Naming someone with @ ----
function closePeople() { people.hidden = true; mention = null; found = []; }
function look() {
  const now = getSelection(), node = now.anchorNode;
  const hit = now.isCollapsed && node?.nodeType === 3 ? /(?:^|\s)@([\p{L}\p{N}._-]{1,40})$/u.exec(node.data.slice(0, now.anchorOffset)) : null;
  if (!hit) return closePeople();
  mention = {node, start: now.anchorOffset - hit[1].length - 1, end: now.anchorOffset, text: hit[1]};
  post({type: 'mention', text: hit[1]});
}
function showPeople(list) {
  found = list; picked = 0;
  if (!list.length) { people.hidden = true; return; }
  people.replaceChildren(...list.map((person, index) => {
    const row = document.createElement('div');
    row.textContent = person.name ? person.name + '  ' + person.address : person.address;
    row.className = index ? '' : 'on';
    row.onmousedown = (event) => { event.preventDefault(); pick(index); };
    return row;
  }));
  const area = document.createRange(); area.setStart(mention.node, mention.start); area.setEnd(mention.node, mention.end);
  const box = area.getBoundingClientRect();
  people.hidden = false;
  people.style.left = Math.min(box.left, innerWidth - people.offsetWidth - 8) + 'px';
  people.style.top = (box.bottom + people.offsetHeight > innerHeight ? box.top - people.offsetHeight : box.bottom + 4) + 'px';
}
function pick(index) {
  const person = found[index], {node, start, end} = mention;
  const area = document.createRange(); area.setStart(node, start); area.setEnd(node, end);
  getSelection().removeAllRanges(); getSelection().addRange(area);
  const name = '@' + (person.name || person.address);
  if (plain) run('insertText', name + ' ');
  else run('insertHTML', '<a href="mailto:' + escape(person.address) + '">' + escape(name) + '</a>&nbsp;');
  post({type: 'mentioned', person});
  closePeople();
}

text.addEventListener('keydown', (event) => {
  if (!people.hidden) {
    const step = {ArrowDown: 1, ArrowUp: -1}[event.key];
    if (step) { picked = (picked + step + found.length) % found.length; [...people.children].forEach((row, i) => { row.className = i === picked ? 'on' : ''; }); event.preventDefault(); return; }
    if (event.key === 'Enter' || event.key === 'Tab') { event.preventDefault(); return pick(picked); }
  }
  if (event.key === 'Tab' && !event.ctrlKey) {
    event.preventDefault();
    const list = getSelection().anchorNode?.parentElement?.closest('li');
    if (list) run(event.shiftKey ? 'outdent' : 'indent');
    else if (event.shiftKey) post({type: 'leave'});
    else run('insertText', '\t');
  }
});
text.addEventListener('input', () => { changed(); look(); });
text.addEventListener('blur', () => { closePeople(); if (timer) report(); });
document.addEventListener('selectionchange', () => {
  const now = getSelection();
  if (now.rangeCount && text.contains(now.anchorNode)) { range = now.getRangeAt(0).cloneRange(); state(); }
});
text.addEventListener('click', (event) => { if (event.target.closest('a')) event.preventDefault(); });
chrome.webview.postMessage('ready');
)js";
