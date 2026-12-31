// The mail being written: one at a time, saved on this computer while you type.
import {useSyncExternalStore} from "react";
import type {EditorEvent, EditorState} from "./bridge";
import {closeEditor, focusEditor, openEditor, readEditor, tellEditor, type Written} from "./editor";
import {ask, failureOf} from "./host";
import {errorKey, longDate, translator, type TextKey} from "./i18n";
import {getMail, hasMail} from "./mailbox";
import {accountOf} from "./names";
import {getState, setSnippets, setView, showAction, showFailure, showToast} from "./store";
import type {Account, Address, DraftContent, DraftFile, Mail, OpenDraft, Snippet} from "./types";

export type Warning = "noSubjectWarn" | "noFileWarn" | "outsideWarn";
export type Draft = {id: number; content: DraftContent; files: readonly DraftFile[]; imagesLeftOut: boolean};

type State = {
  draft: Draft | null;
  snippet: Snippet | null; // being edited; id 0 is a new one
  format: EditorState | null;
  problem: TextKey | null;
  warnings: readonly Warning[];
  busy: boolean;
};

let state: State = {draft: null, snippet: null, format: null, problem: null, warnings: [], busy: false};
const listeners = new Set<() => void>();

function set(next: Partial<State>): void {
  state = {...state, ...next};
  for (const listener of [...listeners]) listener();
}

const subscribe = (listener: () => void) => {
  listeners.add(listener);

  return () => void listeners.delete(listener);
};

export const useCompose = <T>(select: (state: State) => T): T => useSyncExternalStore(subscribe, () => select(state));

// Text

const escapeHtml = (text: string) => text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
const textToHtml = (text: string) => escapeHtml(text).replace(/\r?\n/g, "<br>");
const NAMED: Record<string, string> = {amp: "&", lt: "<", gt: ">", quot: '"', nbsp: " "};

export const htmlToText = (html: string) =>
  html
    .replace(/<(style|script|head)[\s\S]*?<\/\1>/gi, "")
    .replace(/<(br|\/p|\/div|\/tr|\/li|\/h\d)\b[^>]*>/gi, "\n")
    .replace(/<[^>]+>/g, "")
    .replace(/&(?:#(\d+)|(\w+));/g, (all, code?: string, name?: string) => (code ? String.fromCodePoint(Number(code)) : (NAMED[name!] ?? all)))
    .replace(/\n{3,}/g, "\n\n")
    .trim();

const lower = (address: string) => address.toLowerCase();
const same = (a: Address, b: Address) => lower(a.address) === lower(b.address);
const shown = ({name, address}: Address) => (name ? `${name} <${address}>` : address);

export const isAddress = (text: string) => /^[^\s@<>,;"]+@[^\s@<>,;"]+$/.test(text);

// "Ada <ada@example.org>, bob@example.org"; what is not an address stays as it is so it can be corrected.
export const parseAddresses = (text: string): Address[] =>
  text
    .split(/[,;\n]+(?=(?:[^"]*"[^"]*")*[^"]*$)/)
    .map((part) => part.trim())
    .filter(Boolean)
    .map((part) => {
      const [, name, address] = /^(.*?)\s*<([^<>]+)>$/.exec(part) ?? [null, "", part];

      return {name: name.replace(/^"|"$/g, "").trim(), address: address.trim()};
    });

const unique = (people: readonly Address[]) => people.filter((one, at) => people.findIndex((other) => same(one, other)) === at);

// Senders and signatures

export const sendersOf = ({config}: Account): Address[] => [{name: config.name, address: config.address}, ...(config.aliases ?? []), ...(config.behalf ?? []).filter((one) => one.address.toLowerCase() !== config.address.toLowerCase())];

const signatureOf = (account: Account, answer: boolean): string => {
  const id = answer ? account.config.signatureReply : account.config.signature;

  return getState().snippets.find((snippet) => snippet.id === id)?.html ?? "";
};

const START = "<div><br></div>";
const signed = (html: string) => (html ? `<div><br></div><div data-signature="1">${html}</div>` : "");

// Opening and closing

const EMPTY = {
  replyTo: "", to: [], cc: [], bcc: [], subject: "", html: "", text: "", plain: false, priority: "", sensitivity: "", receipt: false, delivery: false,
  inReplyTo: "", references: "",
} satisfies Partial<DraftContent>;

let fresh = false; // the editor has not reported yet; its first report is what was put in
let untouched = false; // nothing was changed since it was made: closing throws it away
let timer: ReturnType<typeof setTimeout> | undefined;
let saving: Promise<unknown> = Promise.resolve();

const SAVE_MS = 1500;

function open(draft: OpenDraft, imagesLeftOut = false, images = false): void {
  const content: DraftContent = {...EMPTY, from: {name: "", address: ""}, ...draft.content};
  set({draft: {id: draft.id, content, files: draft.files, imagesLeftOut}, snippet: null, problem: null, warnings: [], format: null, busy: false});
  fresh = true;
  const {settings} = getState();
  openEditor(
    draft.id,
    {html: content.html, text: content.text, plain: content.plain, images, spelling: settings.spelling, lang: settings.lang, focus: content.to.length > 0},
    images,
    onEditor,
  );
  setView("compose");
}

function onEditor(event: EditorEvent): void {
  if (event.type === "state") {
    const {type: _, ...format} = event;
    set({format});
  } else if (event.type === "change") {
    if (!state.draft) return;
    const {content} = state.draft;
    if (content.html === event.html && content.text === event.text) return;
    change({html: event.html, text: event.text}, fresh);
    fresh = false;
  } else if (event.type === "tooLarge") {
    showToast("errTooLarge", event.name);
  } else if (event.type === "mention") {
    const {text} = event;
    void ask("people/suggest", {text}).then((people) => tellEditor({type: "people", text, people}), () => undefined);
  } else if (event.type === "mentioned" && state.draft) {
    const {to, cc, bcc} = state.draft.content;
    if (![...to, ...cc, ...bcc].some((one) => same(one, event.person))) change({to: [...to, event.person]});
  }
}

export function change(next: Partial<DraftContent>, silent = false): void {
  if (!state.draft) return;
  if (!silent) untouched = false;
  set({draft: {...state.draft, content: {...state.draft.content, ...next}}, warnings: [], problem: null});
  clearTimeout(timer);
  timer = setTimeout(() => void save().catch(showFailure), SAVE_MS);
}

export const setFiles = (id: number, files: readonly DraftFile[]) => {
  if (state.draft?.id !== id) return;
  untouched = false;
  set({draft: {...state.draft, files}, warnings: []});
};

// One at a time, so an older version never ends up on top of a newer one.
export function save(): Promise<unknown> {
  clearTimeout(timer);
  saving = saving.catch(() => undefined).then(() => state.draft && ask("outbox/save", {id: state.draft.id, content: state.draft.content}));

  return saving;
}

async function settle(): Promise<Written | null> {
  const written = await readEditor();
  if (written && state.draft) change({html: written.html, text: written.text}, true);
  await save();

  return written;
}

// Leaves the text editor. The draft stays, unless nothing was done with it.
export async function leave(): Promise<void> {
  const {draft} = state;
  if (!draft) return;
  try {
    await settle();
    const id = draft.id;
    if (state.draft?.id === id) {
      set({draft: null, format: null});
      closeEditor();
    }
    await ask(untouched ? "outbox/remove" : "outbox/close", {id});
  } catch (error) {
    showFailure(error);
  }
}

async function start(content: DraftContent, prepare?: (id: number) => Promise<DraftFile[]>, imagesLeftOut = false, images = false): Promise<void> {
  if (state.busy) return;
  set({busy: true});
  try {
    await leave();
    const {id} = await ask("outbox/save", {content});
    let files: DraftFile[] = [];
    if (prepare) files = await prepare(id).catch((error) => (showFailure(error), []));
    open({id, content, files}, imagesLeftOut, images);
    untouched = true;
  } catch (error) {
    showFailure(error);
  } finally {
    set({busy: false});
  }
}

function accountNow(): Account | undefined {
  const {accounts, folders, folder} = getState();
  const here = folders.find((entry) => entry.id === folder)?.account;

  return accounts.find((account) => account.id === here) ?? accounts[0];
}

export function writeMail(prefill: Partial<DraftContent> = {}): void {
  const account = accountNow();
  if (!account) return;
  const {plainText} = getState().settings;
  const signature = signatureOf(account, false);
  const body = prefill.html ?? (prefill.text ? `<div>${textToHtml(prefill.text)}</div>` : START);
  void start({
    ...EMPTY, account: account.id, from: sendersOf(account)[0], replyTo: account.config.replyTo ?? "", plain: plainText,
    ...prefill,
    html: plainText ? "" : body + signed(signature),
    text: plainText ? `${prefill.text ?? ""}${signature ? `\n\n-- \n${htmlToText(signature)}` : ""}` : "",
  });
}

const PREFIX = /^\s*((re|fw|fwd|antw|doorst|aw|wg)\s*(\[\d+\])?\s*:\s*)+/i;

// A sender must not be able to pass off part of a mail as your own signature or as our quote.
const quotable = (html: string) => html.replace(/\sdata-(signature|quote|grid)\b/gi, " data-x");

export async function answer(how: "reply" | "all" | "forward", id = getState().shown): Promise<void> {
  if (id === null || !hasMail(id) || state.busy) return;
  const mail = getMail(id);
  const account = getState().accounts.find((one) => one.id === mail.account);
  if (!account) return;
  set({busy: true});
  try {
    const [outer, header] = await Promise.all([ask("mail/body", {id}), ask("mail/header", {id})]);
    const inside = outer.secure === "wrapped" ? await ask("mail/secure", {id}) : null;
    const body = inside ?? outer;
    const {settings, imageSenders} = getState();
    const t = translator(settings.lang, settings.tone);
    const senders = sendersOf(account);
    const isMine = (one: Address) => senders.some((sender) => same(sender, one));
    const everyone = [...header.to, ...header.cc];
    const from = [...header.from, ...everyone].map((one) => senders.find((sender) => same(sender, one))).find(Boolean) ?? senders[0];
    const author = header.replyTo.length > 0 ? header.replyTo : header.from;
    const own = header.from.some(isMine); // an answer to your own mail goes to who you wrote to
    const to = how === "forward" ? [] : own ? header.to : author;
    const cc = how === "all" ? everyone.filter((one) => !isMine(one) && !to.some((other) => same(one, other))) : [];
    const lines: [TextKey, string][] = [
      ["fromLabel", header.from.map(shown).join(", ")], ["dateLabel", longDate(mail.date, settings.lang)],
      ["to", header.to.map(shown).join(", ")], ["cc", header.cc.map(shown).join(", ")], ["subject", mail.subject],
    ];
    const intro = lines.filter(([, value]) => value);
    const plain = settings.plainText;
    const signature = signatureOf(account, true);
    const original = body.html ? quotable(body.html) : `<div>${textToHtml(body.text)}</div>`;
    const images = imageSenders.has(mail.address) && mail.signals === "";
    const quote = `<div data-quote="1"><div style="border-top:1px solid #999;padding-top:8px;margin:16px 0">${intro
      .map(([key, value]) => `<b>${escapeHtml(t(key))}:</b> ${escapeHtml(value)}`)
      .join("<br>")}</div>${original}</div>`;
    const quotedText = `\n\n${intro.map(([key, value]) => `${t(key)}: ${value}`).join("\n")}\n\n${body.text.split("\n").map((line) => `> ${line}`).join("\n")}`;
    const subject = `${how === "forward" ? "Fw" : "Re"}: ${mail.subject.replace(PREFIX, "")}`;

    set({busy: false});
    await start(
      {
        ...EMPTY, account: account.id, from, replyTo: account.config.replyTo ?? "", to: unique(to), cc: unique(cc), subject, plain,
        html: plain ? "" : START + signed(signature) + quote,
        text: plain ? `${signature ? `\n\n-- \n${htmlToText(signature)}` : ""}${quotedText}` : "",
        inReplyTo: how === "forward" ? "" : header.messageId,
        references: `${header.references} ${header.messageId}`.trim(),
        answers: id, how: how === "forward" ? "forward" : "reply",
        ...(inside?.encrypted ? {encrypt: true} : {}), // what came in sealed does not leave open by accident
      },
      how === "forward" && body.attachments.length > 0 ? (draft) => ask("outbox/attachFiles", {id: draft, mail: id, ...(inside ? {opened: body.attachments.map((file) => file.id)} : {})}) : undefined,
      !images && !plain && /<img\b[^>]*\ssrc\s*=\s*["']?https?:/i.test(body.html),
      images,
    );
  } catch (error) {
    showFailure(error);
  } finally {
    set({busy: false});
  }
}

export function forwardAsFile(id = getState().shown): void {
  const account = id !== null && hasMail(id) ? accountOf({account: getMail(id).account}) : undefined;
  if (id === null || !account) return;
  const signature = signatureOf(account, true);
  void start(
    {
      ...EMPTY, account: account.id, from: sendersOf(account)[0], replyTo: account.config.replyTo ?? "",
      subject: `Fw: ${getMail(id).subject.replace(PREFIX, "")}`, html: START + signed(signature), answers: id, how: "forward",
    },
    (draft) => ask("outbox/attachMail", {id: draft, mail: id}),
  );
}

export async function openDraft(id: number): Promise<void> {
  if (state.draft?.id === id) return setView("compose");
  try {
    await leave();
    open(await ask("outbox/open", {id}));
    untouched = false;
  } catch (error) {
    showFailure(error);
  }
}

// A mail from the drafts folder.
export async function editMail(mail: Mail): Promise<void> {
  try {
    await leave();
    open(await ask("outbox/edit", {mail: mail.id}));
    untouched = false;
  } catch (error) {
    showFailure(error);
  }
}

// mailto:ada@example.org?subject=Hello&body=...  Only what is safe to take from a link.
export function writeTo(link: string): void {
  const [path, query = ""] = link.replace(/^mailto:/i, "").split("?");
  const decode = (text: string) => {
    try {
      return decodeURIComponent(text);
    } catch {
      return text;
    }
  };
  const fields = new Map(query.split("&").map((pair) => {
    const at = pair.indexOf("=");

    return [pair.slice(0, at).toLowerCase(), decode(pair.slice(at + 1))] as const;
  }));
  writeMail({
    to: parseAddresses([decode(path), fields.get("to") ?? ""].join(",")), cc: parseAddresses(fields.get("cc") ?? ""),
    bcc: parseAddresses(fields.get("bcc") ?? ""), subject: (fields.get("subject") ?? "").replace(/[\r\n]+/g, " "), text: fields.get("body") ?? "",
  });
}

// Changing the draft

export function setSender(account: Account, from: Address): void {
  if (!state.draft) return;
  const {content} = state.draft;
  if (account.id !== content.account && !content.plain) tellEditor({type: "signature", html: signatureOf(account, content.how !== undefined)});
  change({account: account.id, from, replyTo: account.config.replyTo ?? ""});
}

export function setPlain(plain: boolean): void {
  tellEditor({type: "plain", on: plain});
  change({plain});
}

export async function removeFile(file: number): Promise<void> {
  if (!state.draft) return;
  const {id} = state.draft;
  await ask("outbox/removeFile", {id, file}).then((files) => setFiles(id, files), showFailure);
}

export async function addFiles(from: "files/choose" | "files/dropped"): Promise<void> {
  if (!state.draft) return;
  const {id} = state.draft;
  await ask(from, {id}).then((files) => setFiles(id, files), showFailure);
}

export function insert(snippet: Snippet): void {
  tellEditor({type: "html", html: snippet.html, text: htmlToText(snippet.html)});
  if (snippet.kind === "template" && snippet.subject && state.draft?.content.subject === "") change({subject: snippet.subject});
  focusEditor();
}

// Sending

const FILE_WORDS = /\b(attach(ed|ment|ments|ing)?|enclosed|bijlage[ns]?|bijgevoegd|bijgesloten|als bijlage|anhang|angehängt|pi[èe]ces? jointes?)\b/i;
const domainOf = ({address}: Address) => lower(address.slice(address.lastIndexOf("@") + 1));

function warningsFor({content, files}: Draft, own: string): Warning[] {
  const {settings} = getState();
  const home = domainOf(content.from);
  const outside = [...content.to, ...content.cc, ...content.bcc].some((one) => domainOf(one) !== home);

  return [
    ...(content.subject.trim() === "" ? (["noSubjectWarn"] as const) : []),
    ...(files.length === 0 && FILE_WORDS.test(`${content.subject}\n${own}`) ? (["noFileWarn"] as const) : []),
    ...(settings.warnOutside && outside ? (["outsideWarn"] as const) : []),
  ];
}

export async function send(anyway = false, at?: number): Promise<void> {
  if (!state.draft || state.busy) return;
  const {id} = state.draft;
  set({busy: true, problem: null});
  try {
    const written = await settle();
    const {draft} = state;
    if (draft?.id !== id) return;
    const people = [...draft.content.to, ...draft.content.cc, ...draft.content.bcc];
    if (people.length === 0 || people.some((one) => !isAddress(one.address))) return set({problem: "errRecipient"});
    const warnings = anyway ? [] : warningsFor(draft, written?.own ?? draft.content.text);
    if (warnings.length > 0) return set({warnings});

    const {undoSend} = getState().settings;
    await ask("outbox/send", {id, at: at ?? Date.now() + undoSend * 1000});
    set({draft: null, format: null, warnings: []});
    closeEditor();
    setView("mail");
    if (at !== undefined) showToast("planned", draft.content.subject);
    else if (undoSend > 0) showAction("sendingSoon", {text: "doUndo", run: () => void takeBack(id), ms: undoSend * 1000}, draft.content.subject);
  } catch (error) {
    set({problem: errorKey(failureOf(error).code)});
  } finally {
    set({busy: false});
  }
}

export async function takeBack(id: number): Promise<void> {
  try {
    await ask("outbox/stop", {id});
    await openDraft(id);
  } catch (error) {
    showFailure(error);
  }
}

export async function throwAway(id: number): Promise<void> {
  if (state.draft?.id === id) {
    clearTimeout(timer);
    await saving.catch(() => undefined);
    set({draft: null, format: null});
    closeEditor();
    setView("mail");
  }
  await ask("outbox/remove", {id}).catch(showFailure);
}

export async function saveNow(): Promise<void> {
  if (!state.draft) return;
  untouched = false;
  await settle().then(() => showToast("savedDraft"), showFailure);
}

// Signatures, templates and quick texts, written in the same editor

export async function editSnippet(snippet: Snippet): Promise<void> {
  await leave();
  const {settings} = getState();
  set({snippet, format: null, problem: null});
  openEditor(
    0,
    {html: snippet.html || START, text: "", plain: false, images: false, spelling: settings.spelling, lang: settings.lang, focus: false},
    false,
    (event) => event.type === "state" && onEditor(event),
  );
  setView("snippet");
}

export const changeSnippet = (next: Partial<Snippet>) => state.snippet && set({snippet: {...state.snippet, ...next}});

export async function saveSnippet(): Promise<void> {
  const {snippet} = state;
  if (!snippet) return;
  const written = await readEditor();
  try {
    setSnippets(await ask("snippet/save", {...snippet, id: snippet.id || undefined, html: written?.html ?? snippet.html}));
    closeSnippet();
  } catch (error) {
    showFailure(error);
  }
}

export function closeSnippet(): void {
  set({snippet: null, format: null});
  closeEditor();
  setView("settings");
}

export const removeSnippet = (id: number) => ask("snippet/remove", {id}).then(setSnippets, showFailure);

// What is written now becomes a template.
export async function keepAsTemplate(name: string): Promise<void> {
  const written = await readEditor();
  if (!state.draft || !written) return;
  const html = state.draft.content.plain ? `<div>${textToHtml(written.text)}</div>` : written.html;
  await ask("snippet/save", {kind: "template", name, subject: state.draft.content.subject, html}).then(setSnippets, showFailure);
  showToast("savedTemplate", name);
}

// ---- The same mail to everyone separately ----

export type Person = {address: Address; values: Record<string, string>};
export type MergeStop = {warnings: Warning[]; unknown: string[]};

export const MERGE_MAX = 500;
const FIELD = /\{\{([^{}]{1,80})\}\}/g;
const fieldName = (text: string) => text.replace(/<[^>]*>/g, "").replace(/&nbsp;/g, " ").trim().toLowerCase();

const fill = (text: string, values: Record<string, string>, html: boolean) =>
  text.replace(FIELD, (_, name: string) => {
    const value = values[fieldName(name)] ?? "";
    return html ? escapeHtml(value) : value;
  });

// Makes every mail first and only then sends them, so it is all or nothing until the first one leaves.
export async function sendEach(people: readonly Person[], anyway: boolean): Promise<MergeStop | null> {
  if (!state.draft || state.busy || people.length === 0) return null;
  const {id} = state.draft;
  const made: number[] = [];
  let leaving = false;
  set({busy: true, problem: null, warnings: []});
  try {
    const written = await settle();
    const {draft} = state;
    if (draft?.id !== id) return null;
    const {content, files} = draft;
    const known = Object.keys(people[0].values);
    const used = [...`${content.subject} ${content.plain ? content.text : content.html}`.matchAll(FIELD)].map((match) => fieldName(match[1]));
    const unknown = [...new Set(used.filter((name) => !known.includes(name)))];
    const everyone = {...draft, content: {...content, to: people.map((one) => one.address), cc: [], bcc: []}};
    const warnings = anyway ? [] : warningsFor(everyone, written?.own ?? content.text);
    if (unknown.length > 0 || warnings.length > 0) return {warnings, unknown};

    const {answers: _, how: __, ...rest} = content;
    for (const {address, values} of people) {
      const saved = await ask("outbox/save", {content: {
        ...rest, to: [address], cc: [], bcc: [], subject: fill(content.subject, values, false).replace(/[\r\n]+/g, " "),
        html: fill(content.html, values, true), text: fill(content.text, values, false),
      }});
      made.push(saved.id);
      if (files.length > 0) await ask("outbox/copyFiles", {id: saved.id, from: id});
    }
    leaving = true;
    const first = Date.now() + getState().settings.undoSend * 1000;
    for (const [at, one] of made.entries()) await ask("outbox/send", {id: one, at: first + at * 1000});
    set({draft: null, format: null});
    closeEditor();
    setView("outbox");
    showToast("mergeSending", String(made.length));
    await ask("outbox/remove", {id});
  } catch (error) {
    // Once they are leaving, the outbox shows which ones did not.
    if (!leaving) for (const one of made) await ask("outbox/remove", {id: one}).catch(() => undefined);
    set({problem: errorKey(failureOf(error).code)});
  } finally {
    set({busy: false});
  }

  return null;
}
