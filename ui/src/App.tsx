import {creactDocument, setCreactVars, useBridgeEvent, type CrElement, type CrPointerEvent} from "@getcreact/creact";
import {useEffect, useLayoutEffect, useState} from "react";
import {useApp, type AppEvent} from "./bridge";
import {handleKey} from "./commands";
import DialogView from "./components/DialogView";
import FolderTree from "./components/FolderTree";
import AccountView from "./components/AccountView";
import MailView from "./components/MailView";
import Menu from "./components/Menu";
import Splitter from "./components/Splitter";
import Palette from "./components/Palette";
import Panic from "./components/Panic";
import CalendarView from "./components/CalendarView";
import PeopleView from "./components/PeopleView";
import Reminders from "./components/Reminders";
import TasksView from "./components/TasksView";
import SettingsView from "./components/SettingsView";
import ToastView from "./components/ToastView";
import TopBar from "./components/TopBar";
import WindowButtons from "./components/WindowButtons";
import ComposeView from "./components/ComposeView";
import NotesView from "./components/NotesView";
import ProjectsView from "./components/ProjectsView";
import ReceiptsView from "./components/ReceiptsView";
import WrappedView from "./components/WrappedView";
import OrganizeView from "./components/OrganizeView";
import OutboxView from "./components/OutboxView";
import SnippetView from "./components/SnippetView";
import {addFiles, setFiles, writeMail, writeTo} from "./compose";
import {onEditorMessage, reopenEditor} from "./editor";
import {ask, connect} from "./host";
import * as mailWindow from "./mailWindow";
import {closeMenu} from "./menu";
import {generalMenu, textMenu, webMenu} from "./menus";
import {clicked, openLaunchLink, updateTray} from "./notifier";
import {changeSettings, defaults, load, receive, setPalette, setReminders, useStore} from "./store";
import {UNIFIED} from "./mailbox";
import {loadZones} from "./planner";
import {useSpokenFocus} from "./speech";
import {themes} from "./themes";
import * as titleBar from "./titleBar";

const TREE = {min: 170, max: 560, rest: 640}; // rest: for the screen next to it

function TreeSplitter() {
  const {treeWidth, listWidth, pane} = useStore((state) => state.settings);
  const mail = useStore((state) => state.view === "mail" && !state.zero);
  const rest = mail && pane === "right" ? listWidth + 324 : TREE.rest;

  return (
    <Splitter
      pane="right" size={treeWidth} usual={defaults.treeWidth} onSize={(size) => changeSettings({treeWidth: size})}
      range={() => [TREE.min, Math.max(TREE.min, Math.min(TREE.max, window.innerWidth - rest))]}
    />
  );
}

export default function App() {
  const bridge = useApp();
  const settings = useStore((state) => state.settings);
  const view = useStore((state) => state.view);
  const editing = useStore((state) => state.editing);
  const palette = useStore((state) => state.palette);
  const dialog = useStore((state) => state.dialog);
  const unread = useStore((state) => state.unread[UNIFIED] ?? 0);
  const panic = useStore((state) => state.panic);
  const [webViewOk, setWebViewOk] = useState(true);

  useLayoutEffect(() => {
    const vars = Object.entries(themes[settings.theme]).map(([name, color]) => [`--${name}`, color]);
    setCreactVars(Object.fromEntries(vars));
  }, [settings.theme]);

  useEffect(() => {
    connect(bridge);
    void load().then(openLaunchLink);
    ask("planner/reminders", undefined).then(({items}) => setReminders(items), () => {});
    void loadZones().catch(() => undefined); // tried again when the calendar opens
  }, [bridge]);
  useEffect(() => mailWindow.connect((command) => bridge.dispatch(command)), [bridge]);
  useEffect(() => titleBar.connect((command) => bridge.dispatch(command)), [bridge]);
  useEffect(() => mailWindow.setHidden(panic), [panic]);
  useSpokenFocus();
  useEffect(updateTray, [bridge, settings.tray, settings.lang, settings.tone]);
  useEffect(() => mailWindow.dispatch({type: "shell/counter", count: settings.counter ? unread : 0}), [bridge, settings.counter, unread]);

  useEffect(() => {
    const onKey = (event: KeyboardEvent) => {
      const onButton = creactDocument.activeElement?.tagName?.toLowerCase() === "button";
      if (handleKey({key: event.key, ctrl: event.ctrlKey, shift: event.shiftKey}, onButton)) event.preventDefault();
    };
    window.addEventListener("keydown", onKey);

    return () => window.removeEventListener("keydown", onKey);
  }, []);

  useBridgeEvent<AppEvent>((event) => {
    switch (event.type) {
      case "mail/key": handleKey(event); break;
      case "mail/focus":
        closeMenu();
        setPalette(false);
        break; // closes a dialog too
      case "mail/ready":
        setWebViewOk(event.ok);
        mailWindow.resend();
        break;
      case "editor/ready":
        if (!event.ok) setWebViewOk(false);
        reopenEditor();
        mailWindow.resend();
        break;
      case "editor/message": onEditorMessage(event.message); break;
      case "editor/files": setFiles(event.id, event.files); break;
      case "files/dropped": void addFiles("files/dropped"); break;
      case "shell/clicked": clicked(event); break;
      case "shell/write": writeMail(); break;
      case "shell/mailto": writeTo(event.url); break;
      case "editor/menu": webMenu(event); break;
      case "mail/menu": case "mail/link": case "mail/blockedImages": case "window/state": break; // for the parts that show them
      default: receive(event);
    }
  });

  // For every place without a menu of its own.
  const onContextMenu = (event: CrPointerEvent) => {
    if (panic) return;
    const target = event.target as CrElement | null;
    const tag = target?.tagName?.toLowerCase();
    if (target && (tag === "input" || tag === "textarea")) textMenu(event, target);
    else if (!palette && !dialog) generalMenu(event);
  };

  return (
    <div className={`app fx-${settings.effects}`} onContextMenu={onContextMenu}>
      <TopBar />
      <Reminders />
      <div className="body">
        <FolderTree />
        <TreeSplitter />
        {view === "settings" && <SettingsView />}
        {view === "account" && <AccountView key={editing ?? "new"} id={editing} />}
        {view === "calendar" && <CalendarView />}
        {view === "people" && <PeopleView />}
        {view === "tasks" && <TasksView />}
        {view === "compose" && <ComposeView webViewOk={webViewOk} />}
        {view === "snippet" && <SnippetView />}
        {view === "notes" && <NotesView />}
        {view === "projects" && <ProjectsView />}
        {view === "receipts" && <ReceiptsView />}
        {view === "wrapped" && <WrappedView />}
        {view === "organize" && <OrganizeView />}
        {view === "outbox" && <OutboxView />}
        {view === "mail" && <MailView webViewOk={webViewOk} />}
      </div>
      <ToastView />
      {palette && <Palette />}
      {dialog && <DialogView key={JSON.stringify(dialog)} dialog={dialog} />}
      <Menu />
      {panic && <Panic />}
      <WindowButtons />
    </div>
  );
}
