import {getScrollY, getViewportHeight, scrollTo, type CrElement, type CrPointerEvent} from "@getcreact/creact";
import {memo, useLayoutEffect, useMemo, useRef, useState} from "react";
import {formatCount, monthLabel, shortDate, startOfDay, type Lang, type Translate} from "../i18n";
import {useText} from "../useText";
import {mailMenu} from "../menus";
import {titleOf} from "../names";
import {getMail, GMAIL_TABS, hasSplit, tabOf, when, type Filter, type Sort} from "../mailbox";
import {filterOf, getState, gmailInbox, isInbox, openCurrent, openFolder, openTab, selectMail, setFilter, setOpen, setSort, useMail, useStore} from "../store";
import {wtf, WTF_LOUD} from "../wtf";
import Icon from "./Icon";
import Labels from "./Labels";

const ROW = {compact: 50, roomy: 76};
const HEAD = 30;
const OVERSCAN = 8;
const MAX_NAMES = 3; // of the people in a conversation
const FALLBACK_HEIGHT = 900;

// ---- Layout of the list ----
// Rows have a fixed height, so only the date sections need working out, not every row.

type Section = {label: string; start: number; top: number; head: number}; // start is a row index

const addDays = (day: number, count: number) => {
  const date = new Date(day);

  return new Date(date.getFullYear(), date.getMonth(), date.getDate() + count).getTime();
};

// Gives the heading for a date, and the time that heading's period starts.
function headingFinder(t: Translate, lang: Lang): (time: number) => {from: number; label: string} {
  const today = startOfDay(Date.now());
  const monday = addDays(today, -((new Date(today).getDay() + 6) % 7));
  const recent = [
    {from: today, label: t("today")},
    {from: addDays(today, -1), label: t("yesterday")},
    {from: monday, label: t("thisWeek")},
    {from: addDays(monday, -7), label: t("lastWeek")},
  ];

  return (time) => {
    const match = recent.find((period) => time >= period.from);
    if (match) return match;
    const date = new Date(time);

    return {from: new Date(date.getFullYear(), date.getMonth(), 1).getTime(), label: monthLabel(time, lang)};
  };
}

// First index from low up to high where the test fails; it must hold for a leading run only.
function endOfRun(low: number, high: number, holds: (index: number) => boolean): number {
  while (low < high) {
    const middle = (low + high) >> 1;
    if (holds(middle)) low = middle + 1;
    else high = middle;
  }

  return low;
}

function layOut({rows, heads, pinned}: Pick<Readonly<ReturnType<typeof getState>>, "rows" | "heads" | "pinned">, sort: Sort, rowHeight: number, t: Translate, lang: Lang): Section[] {
  if (sort !== "date" && sort !== "oldest") return [{label: "", start: 0, top: 0, head: 0}];

  const headingOf = headingFinder(t, lang);
  const sections: Section[] = [];
  let top = 0;
  const add = (label: string, start: number, end: number) => {
    sections.push({label, start, top, head: HEAD});
    top += HEAD + (end - start) * rowHeight;
  };

  // Mail in an opened conversation stands under the date of the newest one.
  const dateAt = (index: number) => when(getMail(heads.get(rows[index]) ?? rows[index]));
  if (pinned > 0) add(t("pinned"), 0, pinned);
  for (let start = pinned; start < rows.length; ) {
    const {from, label} = headingOf(dateAt(start));
    const end = endOfRun(start + 1, rows.length, (index) => headingOf(dateAt(index)).from === from);
    add(label, start, end);
    start = end;
  }

  return sections;
}

const rowTop = (section: Section, index: number, rowHeight: number) =>
  section.top + section.head + (index - section.start) * rowHeight;

const sectionOf = (sections: Section[], index: number) =>
  sections[Math.max(0, endOfRun(0, sections.length, (at) => sections[at].start <= index) - 1)];

function rowAt(sections: Section[], y: number, rowHeight: number): number {
  const section = sections[Math.max(0, endOfRun(0, sections.length, (at) => sections[at].top <= y) - 1)];

  return section.start + Math.max(0, Math.floor((y - section.top - section.head) / rowHeight));
}

// ---- Rows ----

type RowProps = {id: number; top: number; height: number; lang: Lang};

const Row = memo(function Row({id, top, height, lang}: RowProps) {
  const mail = useMail(id);
  const group = useStore((state) => state.groups.get(id));
  const open = useStore((state) => group !== undefined && state.open.has(mail.thread));
  const child = useStore((state) => state.heads.has(id));
  useStore((state) => (group ? state.revision : 0)); // the row also shows the state of the other mail
  const t = useText();
  const selected = useStore((state) => state.selected.has(id));
  const current = useStore((state) => state.current === id);

  const onClick = (event: CrPointerEvent) =>
    selectMail(id, event.shiftKey ? "range" : event.ctrlKey ? "toggle" : "single");
  // A closed conversation speaks for all of its mail.
  const members = (group && !open ? group : [id]).map(getMail);
  const has = (mark: "unread" | "flagged" | "pinned" | "attachments") => members.some((member) => member[mark]);
  const names = [...new Set(members.map((member) => member.from || member.address))].filter(Boolean).slice(0, MAX_NAMES);
  const signals = members.some((member) => member.signals);
  const meter = useStore((state) => state.settings.wtf && !state.folders.some((folder) => folder.id === mail.folder && folder.kind === "drafts"));
  const absurd = useMemo(() => meter && wtf({subject: mail.subject, text: mail.preview}).score >= WTF_LOUD, [meter, mail.subject, mail.preview]);
  const state = `${child ? " child" : ""}${has("unread") ? " unread" : ""}${selected ? " selected" : ""}${current ? " current" : ""}`;

  return (
    <div className={`row${state}`} style={{top, height}} onClick={onClick} onDoubleClick={openCurrent} onContextMenu={(event) => mailMenu(event, id)}>
      <div className="row-line">
        {group && (
          <button
            className="row-more"
            onClick={(event) => {
              event.stopPropagation();
              setOpen(id, !open);
            }}
          >
            <span>{`${open ? "−" : "+"}${group.length}`}</span>
          </button>
        )}
        <span className="row-from">{names.join(", ") || t("noSender")}</span>
        {signals && <Icon name="warn" />}
        {has("pinned") && <Icon name="pin" />}
        {has("attachments") && <Icon name="clip" />}
        {has("flagged") && <Icon name="flag" />}
        <span className="row-date">{shortDate(when(mail), lang)}</span>
      </div>
      <div className="row-line">
        <span className="row-subject">{mail.subject || t("noSubject")}</span>
        {absurd && !signals && <span className="row-wtf">WTF</span>}
        <Labels mails={members.map((member) => member.id)} small />
      </div>
      {height === ROW.roomy && <span className="row-text">{mail.preview}</span>}
    </div>
  );
});

function Rows() {
  const t = useText();
  const rows = useStore((state) => state.rows);
  const heads = useStore((state) => state.heads);
  const pinned = useStore((state) => state.pinned);
  const sort = useStore((state) => state.sort);
  const current = useStore((state) => state.current);
  const {density, lang, tone} = useStore((state) => state.settings);
  const rowHeight = ROW[density];
  const sections = useMemo(() => layOut({rows, heads, pinned}, sort, rowHeight, t, lang), [rows, heads, pinned, sort, rowHeight, lang, tone]);

  const scroller = useRef<CrElement>(null);
  const [first, setFirst] = useState(0);
  const viewport = getViewportHeight(scroller.current) || FALLBACK_HEIGHT;

  // A scroll still gliding in the previous screen must not carry on here.
  useLayoutEffect(() => scrollTo(scroller.current, 0), []);

  // Keep the current mail in view when it changes by keyboard.
  useLayoutEffect(() => {
    const index = current === null ? -1 : rows.indexOf(current);
    if (index < 0) return;
    const top = rowTop(sectionOf(sections, index), index, rowHeight);
    const visible = getViewportHeight(scroller.current);
    const scroll = getScrollY(scroller.current);
    if (visible === 0) return;
    if (top < scroll + HEAD) scrollTo(scroller.current, Math.max(0, top - HEAD));
    else if (top + rowHeight > scroll + visible) scrollTo(scroller.current, top + rowHeight - visible);
  }, [current, rows, sections, rowHeight]);

  const start = Math.max(0, Math.min(first, rows.length - 1) - OVERSCAN);
  const end = Math.min(rows.length, first + Math.ceil(viewport / rowHeight) + OVERSCAN + 1);
  const last = rows.length - 1;
  const height = rowTop(sectionOf(sections, last), last, rowHeight) + rowHeight;

  return (
    <div className="scroller" ref={scroller} onScroll={(event) => setFirst(rowAt(sections, event.scrollTop, rowHeight))}>
      <div className="rows" style={{height}}>
        {sections.filter((section) => section.head > 0 && section.start >= start && section.start < end).map((section) => (
          <div key={section.label} className="heading" style={{top: section.top, height: HEAD}}><span>{section.label}</span></div>
        ))}
        {rows.slice(start, end).map((id, offset) => {
          const index = start + offset;

          return <Row key={id} id={id} top={rowTop(sectionOf(sections, index), index, rowHeight)} height={rowHeight} lang={lang} />;
        })}
      </div>
    </div>
  );
}

// ---- Head: title, counts, filters and sorting ----

const FILTERS: Filter[] = ["all", "unread", "flagged", "attachment", "toMe", "mentioned"];
const INBOX_FILTERS: Filter[] = ["all", "focused", "other", "unread", "flagged", "attachment", "toMe", "mentioned"];
const SORTS: Sort[] = ["date", "oldest", "sender", "subject"];
const SORT_TEXT = {date: "sortDate", oldest: "sortOldest", sender: "sortSender", subject: "sortSubject"} as const;

export default function MessageList() {
  const t = useText();
  const folder = useStore((state) => state.folder);
  const filter = useStore(filterOf);
  const sort = useStore((state) => state.sort);
  const count = useStore((state) => state.total);
  const unread = useStore((state) => state.unread[folder] ?? 0);
  const lang = useStore((state) => state.settings.lang);

  useStore((state) => state.folders);
  const inbox = isInbox(folder);
  const split = useStore((state) => hasSplit(state.folder));

  const gmail = useStore(gmailInbox);
  const tab = tabOf(folder)?.tab;

  const nextSort = SORTS[(SORTS.indexOf(sort) + 1) % SORTS.length];
  const empty = filter !== "all" ? "emptyFilter" : inbox ? "emptyInbox" : "emptyFolder";

  return (
    <div className="list">
      <div className="list-head">
        <span className="list-title">{titleOf(folder, t)}</span>
        <div className="list-meta">
          <span className="list-count">
            {`${formatCount(count, lang)} ${t(count === 1 ? "message" : "messages")}${unread > 0 ? ` / ${formatCount(unread, lang)} ${t("unreadCount")}` : ""}`}
          </span>
          <button className="sort" onClick={() => setSort(nextSort)}><span>{`${t("sortBy")}: ${t(SORT_TEXT[sort])}`}</span></button>
        </div>
        <div className="filters">
          {(inbox && split ? INBOX_FILTERS : FILTERS).map((entry) => (
            <button key={entry} className={`chip${entry === filter ? " active" : ""}`} onClick={() => setFilter(entry)}>
              <span>{t(entry)}</span>
            </button>
          ))}
        </div>
        {gmail !== null && (
          <div className="filters">
            <button className={`chip${tab ? "" : " active"}`} onClick={() => openFolder(gmail)}><span>{t("allTabs")}</span></button>
            {GMAIL_TABS.map((entry) => (
              <button key={entry} className={`chip${entry === tab ? " active" : ""}`} onClick={() => void openTab(entry, gmail)}><span>{t(entry)}</span></button>
            ))}
          </div>
        )}
      </div>
      {count === 0
        ? <div className="empty"><span>{t(empty)}</span></div>
        : <Rows key={`${folder} ${filter} ${sort}`} />}
    </div>
  );
}
