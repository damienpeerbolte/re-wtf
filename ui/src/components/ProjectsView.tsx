import {getNodeRect, type CrElement, type CrPointerEvent} from "@getcreact/creact";
import {useMemo, useRef, useState} from "react";
import {COLORS} from "../colors";
import {addDays} from "../dates";
import {useEscape} from "../escape";
import {formatCount, shortDate} from "../i18n";
import {allMails, getMail} from "../mailbox";
import {openMenu} from "../menu";
import {listOf, removeItem} from "../organizer";
import {usePlanner} from "../planner";
import {addCards, eventCard, mailCard, moveCard, newProject, noteCard, openCard, saveProject, taskCard} from "../projects";
import {setDialog, showFailure, useStore} from "../store";
import type {Card, Color, NewCard, Project} from "../types";
import {useText} from "../useText";
import Button from "./Button";

const COLUMNS = ["columnTodo", "columnDoing", "columnDone"] as const;
const HITS = 40;
const START_PX = 5; // less is a click

type Drag = {key: number; x: number; y: number; dx: number; dy: number; width: number; on: boolean; column: number; before: number | null};

const inside = (rect: {x: number; y: number; w: number; h: number} | null | undefined, x: number, y: number) =>
  !!rect && x >= rect.x && x < rect.x + rect.w && y >= rect.y && y < rect.y + rect.h;

// Search for something to put on the board, in every account.
function Adder({id, project, onClose}: {id: number; project: Project; onClose: () => void}) {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const lists = useStore((state) => state.lists);
  const revision = useStore((state) => state.revision);
  const today = addDays(Date.now(), 0);
  const planner = usePlanner(addDays(today, -90), addDays(today, 366));
  const [text, setText] = useState("");
  const word = text.trim().toLowerCase();
  const hits = useMemo(() => {
    const has = (...parts: string[]) => parts.some((part) => part.toLowerCase().includes(word));
    const found: NewCard[] = [
      ...listOf(lists, "note").filter(({data}) => data.text.trim() !== "" && has(data.text)).map((note) => noteCard(note.id, note.data)),
      ...(planner?.tasks ?? []).filter((task) => (word !== "" || !task.done) && has(task.title)).map(taskCard),
    ];
    // Of a series only the first one that is still to come.
    const series = new Set<number>();
    for (const event of planner?.events ?? []) {
      if (!has(event.title, event.place) || (word === "" && event.start < today) || series.has(event.id)) continue;
      series.add(event.id);
      found.push(eventCard(event));
    }
    const mails: NewCard[] = [];
    for (const one of allMails()) {
      if (mails.length === HITS) break;
      const mail = getMail(one);
      if (has(mail.subject, mail.from, mail.address)) mails.push(mailCard(mail));
    }

    return word === "" ? [...mails.slice(0, 10), ...found.slice(0, HITS)] : [...found.slice(0, HITS), ...mails];
  }, [word, lists, planner, revision]);

  return (
    <div className="project-adder">
      <div className="toolbar">
        <input className="field-input project-search" autoFocus value={text} placeholder={t("projectSearch")} onChange={(event) => setText(event.target.value ?? "")} />
        <Button keys="Esc" onClick={onClose}>{t("ready")}</Button>
      </div>
      <div className="scroller project-hits">
        {hits.map((card) => {
          const there = project.cards.some((mine) => mine.type === card.type && mine.id === card.id);

          return (
            <button key={`${card.type}-${card.id}`} className="project-hit" disabled={there} onClick={() => void addCards(id, [card]).catch(showFailure)}>
              <span className={`card-type card-${card.type}`}>{t(card.type)}</span>
              <span className={`project-hit-title${there ? " done" : ""}`}>{card.title || t("noTitle")}</span>
              <span className="note-date">{card.date > 0 ? shortDate(card.date, lang) : ""}</span>
            </button>
          );
        })}
        {hits.length === 0 && <span className="empty">{t("noHits")}</span>}
      </div>
    </div>
  );
}

function Board({id, project}: {id: number; project: Project}) {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const [adding, setAdding] = useState(false);
  const [sure, setSure] = useState(false);
  const [drag, setDrag] = useState<Drag | null>(null);
  const columns = useRef<(CrElement | null)[]>([]);
  const nodes = useRef(new Map<number, CrElement>());
  const dragged = useRef(false);
  useEscape(adding, () => setAdding(false));
  useEscape(drag !== null, () => setDrag(null));
  const save = (next: Partial<Project>) => void saveProject(id, {...project, ...next}).catch(showFailure);
  const put = (card: Card, column: number, before: number | null) => save({cards: moveCard(project.cards, card.key, column, before)});

  const down = (event: CrPointerEvent, card: Card) => {
    dragged.current = false;
    const rect = event.button === 0 && getNodeRect(event.currentTarget);
    if (!rect) return;
    event.currentTarget.setPointerCapture(event.pointerId);
    setDrag({key: card.key, x: event.clientX, y: event.clientY, dx: event.clientX - rect.x, dy: event.clientY - rect.y, width: rect.w, on: false, column: card.column, before: card.key});
  };
  const move = (event: CrPointerEvent) => {
    if (!drag) return;
    const {clientX: x, clientY: y} = event;
    if (!drag.on && Math.hypot(x - drag.x, y - drag.y) < START_PX) return;
    dragged.current = true;
    const over = columns.current.findIndex((node) => inside(node && getNodeRect(node), x, y));
    const below = project.cards.find((card) => {
      const node = card.column === over && card.key !== drag.key && nodes.current.get(card.key);
      const rect = node && getNodeRect(node);

      return rect && y < rect.y + rect.h / 2;
    });
    setDrag({...drag, on: true, x, y, column: over, before: below?.key ?? null});
  };
  const up = (card: Card) => {
    if (drag?.on && drag.column >= 0) put(card, drag.column, drag.before);
    setDrag(null);
  };
  const moving = drag?.on ? project.cards.find((card) => card.key === drag.key) : undefined;
  const face = (card: Card) => (
    <>
      <div className="card-top">
        <span className={`card-type card-${card.type}`}>{t(card.type)}</span>
        <span className="note-date">{card.date > 0 ? shortDate(card.date, lang) : ""}</span>
      </div>
      <span className="card-title">{card.title || t("noTitle")}</span>
      {card.detail !== "" && <span className="card-detail">{card.detail}</span>}
    </>
  );

  return (
    <div className="project">
      <div className="toolbar">
        <Button kind="main" active={adding} onClick={() => setAdding(!adding)}>{t("addToBoard")}</Button>
        <Button onClick={() => setDialog({kind: "projectName", id})}>{t("rename")}</Button>
        {(Object.keys(COLORS) as Color[]).map((color) => (
          <button key={color} className={`note-color${project.color === color ? " active" : ""}`} style={{backgroundColor: COLORS[color]}} onClick={() => save({color})} />
        ))}
        <Button kind="hot" onClick={() => (sure ? void removeItem(id) : setSure(true))}>{t(sure ? "sureRemove" : "removeProject")}</Button>
      </div>
      <span className="list-title project-name">{project.name}</span>
      <div className="board">
        {COLUMNS.map((name, column) => {
          const cards = project.cards.filter((card) => card.column === column);

          return (
            <div key={name} className={`column${moving && drag!.column === column ? " column-over" : ""}`} ref={(node) => {
              columns.current[column] = node;
            }}>
              <div className="column-head" style={{borderBottomColor: COLORS[project.color]}}>
                <span>{t(name)}</span><span className="note-date">{formatCount(cards.length, lang)}</span>
              </div>
              <div className="scroller column-cards">
                {cards.map((card) => (
                  <div
                    key={card.key}
                    className={`card${moving === card ? " card-moving" : ""}${moving && drag!.before === card.key ? " card-before" : ""}`}
                    ref={(node) => {
                      if (node) nodes.current.set(card.key, node);
                      else nodes.current.delete(card.key);
                    }}
                    onPointerDown={(event) => down(event, card)}
                    onPointerMove={move}
                    onPointerUp={() => up(card)}
                    onClick={() => !dragged.current && void openCard(card)}
                    onContextMenu={(event) => openMenu(event, [
                      {text: "open", run: () => void openCard(card)}, "line",
                      ...COLUMNS.map((text, to) => to !== column && {text, run: () => put(card, to, null)}), "line",
                      {text: "offBoard", hot: true, run: () => save({cards: project.cards.filter((one) => one.key !== card.key)})},
                    ])}
                  >
                    {face(card)}
                  </div>
                ))}
                {cards.length === 0 && column === 0 && project.cards.length === 0 && <span className="receipt-hint">{t("boardEmpty")}</span>}
              </div>
            </div>
          );
        })}
        {adding && <Adder id={id} project={project} onClose={() => setAdding(false)} />}
      </div>
      {moving && <div className="card card-ghost" style={{left: drag!.x - drag!.dx, top: drag!.y - drag!.dy, width: drag!.width}}>{face(moving)}</div>}
    </div>
  );
}

let last: number | null = null; // the board you were at, for when you come back

export default function ProjectsView() {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const lists = useStore((state) => state.lists);
  const [open, setOpen] = useState(last);
  const projects = [...listOf(lists, "project")].sort((a, b) => a.data.name.localeCompare(b.data.name));
  const shown = projects.find(({id}) => id === open) ?? projects[0];
  const [name, setName] = useState("");
  const choose = (id: number) => {
    last = id;
    setOpen(id);
  };
  const add = () => {
    if (name.trim() === "") return;
    setName("");
    void newProject(name.trim()).then(choose, showFailure);
  };

  return (
    <div className="notes">
      <div className="notes-list projects-list">
        <div className="toolbar">
          <input className="field-input project-new" value={name} placeholder={t("newProject")} onChange={(event) => setName(event.target.value ?? "")}
            onKeyDown={(event) => event.key === "Enter" && add()} />
          <Button kind="main" disabled={name.trim() === ""} onClick={add}>{t("add")}</Button>
        </div>
        <div className="notes-scroll">
          {projects.map(({id, data}) => (
            <button key={id} className={`note${id === shown?.id ? " active" : ""}`} style={{borderLeftColor: COLORS[data.color]}} onClick={() => choose(id)}>
              <span className="note-title">{data.name}</span>
              <span className="note-date">{`${formatCount(data.cards.filter((card) => card.column === 2).length, lang)} / ${formatCount(data.cards.length, lang)} ${t("columnDone").toLowerCase()}`}</span>
            </button>
          ))}
        </div>
      </div>
      {shown ? <Board key={shown.id} id={shown.id} project={shown.data} /> : <div className="reader-empty"><span className="empty-text">{t("noProjects")}</span></div>}
    </div>
  );
}
