import {useEffect, useState} from "react";
import {useEscape} from "../escape";
import {addDays, dateText, parseDate} from "../dates";
import {ask, failureOf} from "../host";
import {dayLabel, errorKey, type TextKey} from "../i18n";
import {openMenu} from "../menu";
import {canChange, changeTask, colorOfCollection, newTask, ofKind, saveTask, usePlanner} from "../planner";
import {taskCard} from "../projects";
import {changeSettings, getState, setDialog, setPending, showFailure, showToast, useStore} from "../store";
import type {Collection, Failure, Task, TaskFields} from "../types";
import {useText} from "../useText";
import Button from "./Button";
import {nameOf} from "./EventForm";
import Field, {Row} from "./Field";
import Options from "./Options";
import Problems from "./Problems";
import RepeatFields from "./RepeatFields";
import Select from "./Select";

type List = "myDay" | "scheduled" | "starred" | "allTasks" | "finished" | number;
const SMART = ["myDay", "scheduled", "starred", "allTasks", "finished"] as const;

const togglePick = (id: number) => {
  const {myDay} = getState().settings;
  const day = addDays(Date.now(), 0);
  const tasks = myDay.day === day ? myDay.tasks : [];
  changeSettings({myDay: {day, tasks: tasks.includes(id) ? tasks.filter((one) => one !== id) : [...tasks, id]}});
};

export default function TasksView() {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const accounts = useStore((state) => state.accounts);
  const picked = useStore((state) => state.settings.myDay);
  const pending = useStore((state) => state.pending);
  const today = addDays(Date.now(), 0);
  const tomorrow = addDays(today, 1);
  const planner = usePlanner(today, tomorrow);
  const [list, setList] = useState<List>("myDay");
  const [text, setText] = useState("");
  const [editing, setEditing] = useState<{id?: number; collection: number; task: TaskFields} | null>(null);
  useEscape(editing !== null, () => setEditing(null));
  const [name, setName] = useState<string | null>(null);
  const collections = ofKind(planner?.collections ?? [], "tasks");
  const target = collections.find((one) => one.id === list && canChange(one)) ?? collections.find(canChange);
  const tasks = planner?.tasks ?? [];
  const mine = picked.day === today ? picked.tasks : [];

  useEffect(() => {
    if (!planner || pending?.taskId === undefined) return;
    setPending(null);
    const task = tasks.find(({id}) => id === pending.taskId);
    if (task) setEditing({id: task.id, collection: task.collection, task});
    else showToast("cardGone");
  }, [planner, pending]);
  useEffect(() => {
    if (!planner || !pending?.task || !target) return;
    setPending(null);
    setEditing({collection: target.id, task: {...newTask(), ...pending.task}});
  }, [planner, pending]);

  const inList = (task: Task, which: List): boolean => {
    if (which === "finished") return task.done;
    if (typeof which === "number") return task.collection === which;
    if (task.done) return false;
    if (which === "myDay") return mine.includes(task.id) || (task.due > 0 && task.due < tomorrow);
    if (which === "scheduled") return task.due > 0;
    return which === "allTasks" || task.starred;
  };
  const shown = tasks.filter((task) => inList(task, list))
    .sort((a, b) => Number(a.done) - Number(b.done) || (a.due || Infinity) - (b.due || Infinity) || Number(b.starred) - Number(a.starred) || a.title.localeCompare(b.title));

  const add = async () => {
    if (!target || text.trim() === "") return;
    try {
      await saveTask(target.id, {...newTask(), title: text.trim(), due: list === "myDay" || list === "scheduled" ? today : 0, starred: list === "starred"});
      setText("");
    } catch (error) {
      showFailure(error);
    }
  };
  const addList = async () => {
    if (!name?.trim()) return;
    try {
      await ask("planner/collection", {account: 0, kind: "tasks", name: name.trim(), color: "#9150f0"});
      setName(null);
    } catch (error) {
      showFailure(error);
    }
  };

  if (editing) return <TaskForm key={editing.id ?? "new"} start={editing} collections={collections} onClose={() => setEditing(null)} />;
  const own = collections.find((one) => one.id === list && one.account === 0 && one.name !== "");

  return (
    <div className="calendar">
      <div className="cal-main">
        <div className="toolbar cal-toolbar">
          <input className="field-input task-add" value={text} placeholder={t("addTask")} disabled={!target} onChange={(event) => setText(event.target.value ?? "")}
            onKeyDown={(event) => event.key === "Enter" && void add()} />
          <Button kind="main" disabled={!target || text.trim() === ""} onClick={() => void add()}>{t("add")}</Button>
        </div>
        <div className="scroller cal-list">
          {shown.map((task) => {
            const source = collections.find((one) => one.id === task.collection);
            const late = !task.done && task.due > 0 && task.due < today;

            return (
              <div key={task.id} className="task" onContextMenu={(event) => openMenu(event, [
                {text: "open", run: () => setEditing({id: task.id, collection: task.collection, task})},
                canChange(source) && {text: task.done ? "taskAgain" : "taskReady", run: () => void changeTask(task, {done: !task.done})},
                canChange(source) && {text: task.starred ? "unstar" : "star", run: () => void changeTask(task, {starred: !task.starred})},
                !task.done && {text: mine.includes(task.id) ? "notMyDay" : "toMyDay", run: () => togglePick(task.id)},
                {text: "addToProject", run: () => setDialog({kind: "project", cards: [taskCard(task)]})},
                "line",
                canChange(source) && {text: "doDelete", hot: true, sure: true, run: () => void ask("planner/remove", {id: task.id}).catch(showFailure)},
              ])}>
                <button className={`task-check${task.done ? " task-done" : ""}`} disabled={!canChange(source)} onClick={() => void changeTask(task, {done: !task.done})}><span>{task.done ? "x" : ""}</span></button>
                <button className="planner-line task-line" onClick={() => setEditing({id: task.id, collection: task.collection, task})}>
                  <span className={`planner-title${task.done ? " done" : ""}`}>{task.title || t("noTitle")}</span>
                  {task.rule && <span className="planner-note">{t("repeats")}</span>}
                  <span className={`planner-note${late ? " task-late" : ""}`}>{task.due > 0 ? dayLabel(task.due, lang) : ""}</span>
                </button>
                {!task.done && <Button active={mine.includes(task.id)} onClick={() => togglePick(task.id)}>{t("myDay")}</Button>}
                <Button active={task.starred} disabled={!canChange(source)} onClick={() => void changeTask(task, {starred: !task.starred})}>{t("star")}</Button>
              </div>
            );
          })}
          {planner && shown.length === 0 && <span className="empty">{t(list === "myDay" ? "myDayEmpty" : "plannerEmpty")}</span>}
        </div>
      </div>
      <div className="cal-side">
        {SMART.map((one) => <ListLine key={one} text={t(one)} count={one === "finished" ? 0 : tasks.filter((task) => inList(task, one)).length} active={list === one} onClick={() => setList(one)} />)}
        <span className="settings-sub cal-side-title">{t("lists")}</span>
        {collections.map((one) => (
          <ListLine key={one.id} text={nameOf(one, accounts, t("thisComputer"))} color={colorOfCollection(one)} active={list === one.id}
            count={tasks.filter((task) => task.collection === one.id && !task.done).length} onClick={() => setList(one.id)} />
        ))}
        <Problems part="tasks" />
        <div className="cal-actions">
          {name === null ? <Button onClick={() => setName("")}>{t("newList")}</Button> : (
            <>
              <Field label={t("name")} value={name} autoFocus onChange={setName} onEnter={() => void addList()} />
              <div className="setting-options">
                <Button kind="main" disabled={name.trim() === ""} onClick={() => void addList()}>{t("add")}</Button>
                <Button onClick={() => setName(null)}>{t("cancel")}</Button>
              </div>
            </>
          )}
          {own && <RemoveList key={own.id} list={own} empty={!tasks.some((task) => task.collection === own.id)} onDone={() => setList("allTasks")} />}
        </div>
      </div>
    </div>
  );
}

function ListLine({text, count, active, color, onClick}: {text: string; count: number; active: boolean; color?: string; onClick: () => void}) {
  return (
    <button className={`cal-toggle task-list${active ? " people-open" : ""}`} onClick={onClick}>
      {color && <div className="swatch planner-swatch" style={{backgroundColor: color}} />}
      <span className="cal-line-name">{text}</span>
      {count > 0 && <span className="planner-note">{count}</span>}
    </button>
  );
}

function RemoveList({list, empty, onDone}: {list: Collection; empty: boolean; onDone: () => void}) {
  const t = useText();
  const [sure, setSure] = useState(empty);
  const remove = () => ask("planner/collection", {id: list.id, account: 0, kind: "tasks", name: list.name, color: list.color, remove: true}).then(onDone, showFailure);

  return <Button kind="hot" onClick={() => (sure ? void remove() : setSure(true))}>{t(sure && !empty ? "listWithTasks" : "deleteList")}</Button>;
}

function TaskForm({start, collections, onClose}: {start: {id?: number; collection: number; task: TaskFields}; collections: readonly Collection[]; onClose: () => void}) {
  const t = useText();
  const accounts = useStore((state) => state.accounts);
  const [task, setTask] = useState(start.task);
  const [due, setDue] = useState(task.due > 0 ? dateText(task.due) : "");
  const [collection, setCollection] = useState(start.collection);
  const [problem, setProblem] = useState<Failure | null>(null);
  const source = collections.find((one) => one.id === collection);
  const change = (next: Partial<TaskFields>) => setTask({...task, ...next});
  const setDay = (day: number) => {
    setDue(day > 0 ? dateText(day) : "");
    change({due: day, ...(day === 0 && {rule: ""})});
  };
  const badDate = due.trim() !== "" && parseDate(due) === null;
  const run = async (work: () => Promise<unknown>) => {
    try {
      await work();
      onClose();
    } catch (error) {
      setProblem(failureOf(error));
    }
  };
  const today = addDays(Date.now(), 0);
  const quick: [TextKey, number][] = [["today", today], ["tomorrow", addDays(today, 1)], ["nextWeek", addDays(today, 7)], ["withoutDate", 0]];

  return (
    <div className="settings">
      <div className="settings-head">
        <span className="list-title">{t(start.id === undefined ? "newTask" : "task")}</span>
        <Button onClick={onClose}>{t("back")}</Button>
      </div>
      {problem && <div className="form-problem"><span className="form-problem-title">{t(errorKey(problem.code))}</span></div>}
      <div className="form-part">
        <Field label={t("title")} value={task.title} autoFocus={start.id === undefined} onChange={(title) => change({title})} />
        <Field label={t("due")} value={due} placeholder="2027-01-31" onChange={(text) => {
          setDue(text);
          const day = parseDate(text);
          if (day !== null || text.trim() === "") change({due: day ?? 0});
        }} />
        <Options label="" value={task.due} options={quick.map(([text, day]) => [day, t(text)] as const)} onChange={setDay} />
        {task.due > 0 && source?.service !== "google" && <RepeatFields rule={task.rule} start={task.due} allDay onChange={(rule) => change({rule})} />}
        <Options label={t("star")} value={task.starred} options={[[false, t("off")], [true, t("on")]]} onChange={(starred) => change({starred})} />
        <Row label={t("fieldText")}><textarea className="field-input organize-text" value={task.text} onChange={(event) => change({text: event.target.value ?? ""})} /></Row>
        <Row label={t("lists")}>
          <Select value={collection} options={collections.filter((one) => canChange(one) || one.id === start.collection).map((one) => [one.id, nameOf(one, accounts, t("thisComputer"))] as const)} onChange={setCollection} />
        </Row>
      </div>
      <div className="setting-options">
        <Button kind="main" disabled={badDate || task.title.trim() === "" || !canChange(source)} onClick={() => void run(() => saveTask(collection, task, start.id))}>{t("save")}</Button>
        {start.id !== undefined && canChange(source) && <Button kind="hot" onClick={() => void run(() => ask("planner/remove", {id: start.id!}))}>{t("doDelete")}</Button>}
      </div>
    </div>
  );
}
