import {setFocus, type CrElement} from "@getcreact/creact";
import {useEffect, useRef, useState, type ReactNode} from "react";
import {colorOf} from "../colors";
import {ask, failureOf} from "../host";
import {errorKey, formatCount, longDate, type TextKey} from "../i18n";
import {useText} from "../useText";
import {getMail, idsIn, labelsOf} from "../mailbox";
import {setHole} from "../mailWindow";
import {accountName, accountOf, folderName, folderTree} from "../names";
import {askErase, copyTo, erase, getState, moveTo, openFolder, setDialog, setView, targets, toggleFavorite, toggleLabel, showFailure, showToast, useStore, type Dialog} from "../store";
import {listOf, parseTime, runStep, saveItem, snooze, snoozeTimes, sweep, sweepable, blockSenders, cleanThread, ignoreThread, trustSenders, type Broom} from "../organizer";
import {fileSize} from "../names";
import {addCards, newProject, projectsOf, saveProject} from "../projects";
import type {Folder, MailHeader, NewCard} from "../types";
import Options from "./Options";
import {useNodeRect} from "../useNodeRect";
import Button from "./Button";

const close = () => setDialog(null);

function Frame({title, children}: {title: string; children: ReactNode}) {
  const panel = useNodeRect(setHole);

  return (
    <>
      <div className="palette-away" onClick={close} />
      <div className="palette" ref={panel}>
        <span className="dialog-title">{title}</span>
        {children}
      </div>
    </>
  );
}

// Runs work on the server; the dialog closes when it worked and says why when it did not.
function useWork(): {busy: boolean; problem: TextKey | null; run: (work: () => Promise<unknown>) => void} {
  const [busy, setBusy] = useState(false);
  const [problem, setProblem] = useState<TextKey | null>(null);
  const run = (work: () => Promise<unknown>) => {
    if (busy) return;
    setBusy(true);
    setProblem(null);
    work().then(close, (error) => {
      setProblem(errorKey(failureOf(error).code));
      setBusy(false);
    });
  };

  return {busy, problem, run};
}

const Problem = ({text}: {text: TextKey | null}) => {
  const t = useText();

  return text && <span className="dialog-problem">{t(text)}</span>;
};

type ConfirmProps = {title: string; text: string; yes: TextKey; work: () => Promise<unknown>};

function Confirm({title, text, yes, work}: ConfirmProps) {
  const t = useText();
  const {busy, problem, run} = useWork();

  return (
    <Frame title={title}>
      <span className="dialog-text">{text}</span>
      <Problem text={problem} />
      <div className="dialog-buttons">
        <Button kind="hot" disabled={busy} onClick={() => run(work)}>{t(yes)}</Button>
        <Button keys="Esc" onClick={close}>{t("cancel")}</Button>
      </div>
    </Frame>
  );
}

function NameForm({title, start, hint = "folderNameHint", work}: {title: string; start: string; hint?: TextKey; work: (name: string) => Promise<unknown>}) {
  const t = useText();
  const [name, setName] = useState(start);
  const {busy, problem, run} = useWork();
  const input = useRef<CrElement>(null);
  useEffect(() => setFocus(input.current), []);
  const submit = () => {
    if (name.trim() !== "") run(() => work(name.trim()));
  };

  return (
    <Frame title={title}>
      <input
        className="palette-input"
        ref={input}
        value={name}
        placeholder={t(hint)}
        onChange={(event) => setName(event.target.value ?? "")}
        onKeyDown={(event) => {
          if (event.key !== "Enter") return;
          submit();
          event.preventDefault();
        }}
      />
      <Problem text={problem} />
      <div className="dialog-buttons">
        <Button kind="main" disabled={busy || name.trim() === ""} onClick={submit}>{t("save")}</Button>
        <Button keys="Esc" onClick={close}>{t("cancel")}</Button>
      </div>
    </Frame>
  );
}

type Option = {id: string; label: string; depth: number};

// A list of folders to pick from; typing narrows it down.
function Picker({title, options, problem, hint = "pickFolder", onPick}: {title: string; hint?: TextKey; options: Option[]; problem?: TextKey | null; onPick: (id: string) => void}) {
  const t = useText();
  const [query, setQuery] = useState("");
  const [index, setIndex] = useState(0);
  const input = useRef<CrElement>(null);
  const active = useRef<CrElement>(null);
  useEffect(() => setFocus(input.current), []);
  useEffect(() => active.current?.scrollIntoView({block: "nearest"}), [index]);
  const word = query.trim().toLowerCase();
  const hits = options.filter((option) => option.label.toLowerCase().includes(word));

  return (
    <Frame title={title}>
      <input
        className="palette-input"
        ref={input}
        value={query}
        placeholder={t(hint)}
        onChange={(event) => {
          setQuery(event.target.value ?? "");
          setIndex(0);
        }}
        onKeyDown={(event) => {
          if (event.key === "Enter") {
            if (hits[index]) onPick(hits[index].id);
          } else if (event.key === "ArrowDown") setIndex(Math.min(index + 1, hits.length - 1));
          else if (event.key === "ArrowUp") setIndex(Math.max(index - 1, 0));
          else return;
          event.preventDefault();
        }}
      />
      <Problem text={problem ?? null} />
      <div className="palette-hits">
        {hits.map((option, at) => (
          <div key={option.id} ref={at === index ? active : undefined} className={`hit${at === index ? " active" : ""}`} onClick={() => onPick(option.id)}>
            <span className="hit-label" style={{paddingLeft: word ? 0 : option.depth * 16}}>{option.label}</span>
          </div>
        ))}
        {hits.length === 0 && <div className="palette-none"><span>{t("noHits")}</span></div>}
      </div>
    </Frame>
  );
}

function FolderMenu({folder}: {folder: Folder}) {
  const t = useText();
  const favorite = useStore((state) => state.settings.favorites.includes(folder.id));
  const own = folder.kind === "custom";
  const canEmpty = folder.kind === "trash" || folder.kind === "spam";
  const item = (text: TextKey, run: () => void) => (
    <div key={text} className="hit" onClick={run}><span className="hit-label">{t(text)}</span></div>
  );

  return (
    <Frame title={folderName(folder, t)}>
      <div className="palette-hits">
        {canEmpty && item("emptyThis", () => {
          close();
          askErase(idsIn(folder.id));
        })}
        {item("newSubfolder", () => setDialog({kind: "create", account: folder.account, parent: folder.id}))}
        {own && item("renameFolder", () => setDialog({kind: "rename", folder: folder.id}))}
        {own && item("moveFolder", () => setDialog({kind: "place", folder: folder.id}))}
        {item(favorite ? "removeFavorite" : "addFavorite", () => {
          toggleFavorite(folder.id);
          close();
        })}
        {item("copyFolderTo", () => setDialog({kind: "transfer", folder: folder.id}))}
        {item("serverFolders", () => setDialog({kind: "server", account: folder.account}))}
        {own && item("deleteFolder", () => setDialog({kind: "drop", folder: folder.id}))}
      </div>
    </Frame>
  );
}

const leafOf = (folder: Folder) => folder.name.slice(folder.name.lastIndexOf("/") + 1);
const TOP = "";

function PlaceFolder({folder}: {folder: Folder}) {
  const t = useText();
  const {busy, problem, run} = useWork();
  const folders = getState().folders.filter((entry) => entry.account === folder.account);
  // Not into itself, nor into anything below it.
  const possible = folderTree(folders, t).filter((branch) => !`${branch.folder.name}/`.startsWith(`${folder.name}/`));
  const options = [{id: TOP, label: t("topLevel"), depth: 0}, ...possible.map(({folder: {id}, label, depth}) => ({id, label, depth}))];
  const place = (parent: string) => {
    if (!busy) run(() => ask("folder/rename", {account: folder.account, id: folder.id, parent: parent || undefined, name: leafOf(folder)}));
  };

  return <Picker title={`${t("moveFolder")}: ${leafOf(folder)}`} options={options} problem={problem} onPick={place} />;
}

function MoveMail({copy}: {copy: boolean}) {
  const t = useText();
  const {busy, problem, run} = useWork();
  const title = t(copy ? "doCopy" : "doMove");
  const {accounts, folders} = getState();
  // The account of the mail comes first.
  const home = targets().length > 0 ? getMail(targets()[0]).account : 0;
  const order = [...accounts].sort((a, b) => Number(b.id === home) - Number(a.id === home));

  return (
    <Picker
      title={title}
      problem={problem}
      options={order.flatMap((account) => folderTree(folders.filter((folder) => folder.account === account.id), t).map(({folder, label, depth}) => ({
        id: folder.id, label: order.length > 1 ? `${accountName(account)} / ${label}` : label, depth,
      })))}
      onPick={(id) => {
        const folder = folders.find((entry) => entry.id === id)!;
        if (copy) {
          if (!busy) run(() => copyTo(folder));
          return;
        }
        close();
        moveTo(folder);
      }}
    />
  );
}

function PickProject({cards}: {cards: readonly NewCard[]}) {
  const t = useText();
  const {problem, run} = useWork();
  const [fresh, setFresh] = useState(false);
  const projects = projectsOf();
  if (fresh || projects.length === 0) {
    return <NameForm title={t("newProject")} start="" hint="name" work={async (name) => addCards(await newProject(name), cards)} />;
  }

  return (
    <Picker
      title={t("addToProject")}
      hint="pickProject"
      problem={problem}
      options={[...projects.map(({id, data}) => ({id: String(id), label: data.name, depth: 0})), {id: "", label: `+ ${t("newProject")}`, depth: 0}]}
      onPick={(id) => (id === "" ? setFresh(true) : run(() => addCards(Number(id), cards)))}
    />
  );
}

function LabelMail() {
  const t = useText();
  const categories = useStore((state) => state.categories);
  useStore((state) => state.revision);
  const mails = targets().map(getMail);

  return (
    <Frame title={t("doLabel")}>
      <div className="palette-hits">
        {categories.map(({id, name, color, keyword}) => (
          <div key={id} className="hit" onClick={() => toggleLabel(keyword)}>
            <div className="swatch swatch-big" style={{backgroundColor: colorOf(color)}} />
            <span className="hit-label">{name}</span>
            {mails.length > 0 && mails.every((mail) => labelsOf(mail).includes(keyword)) && <span className="label-on">{t("on")}</span>}
          </div>
        ))}
        {categories.length === 0 && <div className="palette-none"><span>{t("noCategories")}</span></div>}
      </div>
      <div className="dialog-buttons"><Button kind="main" keys="Esc" onClick={close}>{t("done")}</Button></div>
    </Frame>
  );
}

const Line = ({text, note, run}: {text: string; note?: string; run: () => void}) => (
  <div className="hit" onClick={run}>
    <span className="hit-label">{text}</span>
    {note && <span className="hit-note">{note}</span>}
  </div>
);

function Snooze() {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const [own, setOwn] = useState("");
  const asleep = targets().some((id) => getMail(id).snoozed > 0);
  const go = (time: number) => {
    close();
    snooze(time);
  };
  const time = parseTime(own);

  return (
    <Frame title={t("doSnooze")}>
      <div className="palette-hits">
        {asleep && <Line text={t("wakeNow")} run={() => go(0)} />}
        {snoozeTimes().map(([text, at]) => <Line key={text} text={t(text)} note={longDate(at, lang)} run={() => go(at)} />)}
      </div>
      <input
        autoFocus className="palette-input" value={own} placeholder={`${t("ownTime")}: 2027-01-31 09:30`}
        onChange={(event) => setOwn(event.target.value ?? "")}
        onKeyDown={(event) => {
          if (event.key === "Enter" && time) go(time);
        }}
      />
      <div className="dialog-buttons">
        <Button kind="main" disabled={!time} onClick={() => time && go(time)}>{t("doSnooze")}</Button>
        <Button keys="Esc" onClick={close}>{t("cancel")}</Button>
      </div>
    </Frame>
  );
}

function Steps() {
  const t = useText();
  const steps = listOf(useStore((state) => state.lists), "step");

  return (
    <Frame title={t("steps")}>
      <div className="palette-hits">
        {steps.map((step) => (
          <Line key={step.id} text={step.data.name} run={() => {
            close();
            runStep(step);
          }} />
        ))}
        <Line text={t("manageSteps")} run={() => setView("organize")} />
      </div>
    </Frame>
  );
}

function More() {
  const t = useText();
  const current = useStore((state) => state.current);
  const ignored = useStore((state) => current !== null && state.ignored.has(getMail(current).thread));
  const does = (work: () => unknown) => () => {
    close();
    void work();
  };
  const save = async () => {
    if (current === null) return;
    try {
      const {name} = await ask("mail/save", {id: current, name: getMail(current).subject || t("noSubject")});
      if (name !== "") showToast("savedFile", name);
    } catch (error) {
      showFailure(error);
    }
  };

  return (
    <Frame title={t("more")}>
      <div className="palette-hits">
        <Line text={t("steps")} run={() => setDialog({kind: "steps"})} />
        <Line text={t("doCopy")} run={() => setDialog({kind: "copy"})} />
        <Line text={t("blockSender")} run={does(blockSenders)} />
        <Line text={t("trustSender")} run={does(trustSenders)} />
        <Line text={t(ignored ? "unignoreThread" : "ignoreThread")} run={does(ignoreThread)} />
        <Line text={t("cleanThread")} run={does(cleanThread)} />
        {current !== null && <Line text={t("saveMail")} run={does(save)} />}
        {current !== null && <Line text={t("showSource")} run={() => setDialog({kind: "source", id: current})} />}
      </div>
    </Frame>
  );
}

function Source({id}: {id: number}) {
  const t = useText();
  const [header, setHeader] = useState<MailHeader | null>(null);
  const [problem, setProblem] = useState<TextKey | null>(null);
  useEffect(() => {
    ask("mail/header", {id}).then(setHeader, (error) => setProblem(errorKey(failureOf(error).code)));
  }, [id]);

  return (
    <Frame title={t("showSource")}>
      <Problem text={problem} />
      {header && <span className="dialog-text">{header.checks ? `${t("serverChecked")}: ${header.checks}` : t("noChecks")}</span>}
      <div className="palette-hits"><span className="source">{header?.source ?? ""}</span></div>
      <div className="dialog-buttons"><Button keys="Esc" onClick={close}>{t("done")}</Button></div>
    </Frame>
  );
}

function BroomForm() {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  useStore((state) => state.revision);
  const [broom, setBroom] = useState<Broom>({days: 30, keepUnread: true});
  const mails = sweepable(broom);

  return (
    <Frame title={t("fuckIt")}>
      <span className="dialog-text">{t("fuckItText")}</span>
      <div className="dialog-form">
        <Options label={t("olderThan")} value={broom.days} options={[0, 7, 30, 90].map((days) => [days, days === 0 ? t("everything") : `${days} ${t("days")}`] as const)} onChange={(days) => setBroom({...broom, days})} />
        <Options label={t("unread")} value={broom.keepUnread} options={[[true, t("keep")], [false, t("doArchive")]]} onChange={(keepUnread) => setBroom({...broom, keepUnread})} />
      </div>
      <div className="palette-hits">
        {mails.slice(0, 5).map((mail) => <div key={mail.id} className="hit"><span className="hit-label">{`${mail.from || mail.address}: ${mail.subject || t("noSubject")}`}</span></div>)}
      </div>
      <div className="dialog-buttons">
        <Button kind="hot" disabled={mails.length === 0} onClick={() => {
          close();
          sweep(broom);
        }}>{`${t("doArchive")}: ${formatCount(mails.length, lang)}`}</Button>
        <Button keys="Esc" onClick={close}>{t("cancel")}</Button>
      </div>
    </Frame>
  );
}

// How full the mailbox is, and which folders the server lists for your other programs.
function ServerInfo({account}: {account: number}) {
  const t = useText();
  const folders = useStore((state) => state.folders).filter((folder) => folder.account === account);
  const [info, setInfo] = useState<{used: number; limit: number; subscribed: string[]} | null>(null);
  const [failed, setFailed] = useState<TextKey | null>(null);
  useEffect(() => {
    ask("account/server", {account}).then(setInfo, (error) => setFailed(errorKey(failureOf(error).code)));
  }, [account]);
  const change = async (id: string, on: boolean) => {
    if (!info) return;
    try {
      await ask("folder/subscribe", {account, id, on});
      setInfo({...info, subscribed: on ? [...info.subscribed, id] : info.subscribed.filter((entry) => entry !== id)});
    } catch (error) {
      setFailed(errorKey(failureOf(error).code));
    }
  };

  return (
    <Frame title={t("serverFolders")}>
      <Problem text={failed} />
      {info && info.limit > 0 && <span className="dialog-text">{`${t("spaceUsed")}: ${fileSize(info.used)} / ${fileSize(info.limit)} (${Math.round(info.used / info.limit * 100)}%)`}</span>}
      <span className="dialog-text">{t("subscribeHint")}</span>
      <div className="palette-hits">
        {info && folderTree(folders, t).map(({folder, label}) => {
          const on = info.subscribed.includes(folder.id);

          return <Line key={folder.id} text={label} note={t(on ? "on" : "off")} run={() => void change(folder.id, !on)} />;
        })}
      </div>
      <div className="dialog-buttons"><Button keys="Esc" onClick={close}>{t("done")}</Button></div>
    </Frame>
  );
}

const AT_ONCE = 100;

// The original stays, so nothing is lost when the connection drops halfway.
function CopyFolder({folder}: {folder: Folder}) {
  const t = useText();
  const {problem, busy, run} = useWork();
  const accounts = getState().accounts.filter(({id}) => id !== folder.account);
  const copy = async (account: number) => {
    const ids = idsIn(folder.id);
    const {id} = await ask("folder/create", {account, parent: undefined, name: leafOf(folder)});
    for (let at = 0; at < ids.length; at += AT_ONCE) await ask("mails/transfer", {ids: ids.slice(at, at + AT_ONCE), folder: id});
    showToast("folderCopied", leafOf(folder));
  };

  return (
    <Frame title={`${t("copyFolderTo")}: ${leafOf(folder)}`}>
      <Problem text={problem} />
      <span className="dialog-text">{t(busy ? "transferring" : accounts.length === 0 ? "needsSecondAccount" : "copyFolderText")}</span>
      <div className="palette-hits">{!busy && accounts.map((account) => <Line key={account.id} text={accountName(account)} run={() => run(() => copy(account.id))} />)}</div>
    </Frame>
  );
}

export default function DialogView({dialog}: {dialog: Dialog}) {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const folders = useStore((state) => state.folders);

  if (dialog.kind === "move" || dialog.kind === "copy") return <MoveMail copy={dialog.kind === "copy"} />;
  if (dialog.kind === "project") return <PickProject cards={dialog.cards} />;
  if (dialog.kind === "projectName") {
    const project = projectsOf().find(({id}) => id === dialog.id);

    return project ? <NameForm title={t("rename")} start={project.data.name} hint="name" work={(name) => saveProject(project.id, {...project.data, name})} /> : null;
  }
  if (dialog.kind === "labels") return <LabelMail />;
  if (dialog.kind === "snooze") return <Snooze />;
  if (dialog.kind === "steps") return <Steps />;
  if (dialog.kind === "more") return <More />;
  if (dialog.kind === "broom") return <BroomForm />;
  if (dialog.kind === "source") return <Source id={dialog.id} />;
  if (dialog.kind === "server") return <ServerInfo account={dialog.account} />;
  if (dialog.kind === "search") {
    const {text} = dialog;

    return <NameForm title={t("saveSearch")} start={text} hint="name" work={(name) => saveItem("search", {name, text})} />;
  }
  if (dialog.kind === "erase") {
    const {ids} = dialog;
    const what = `${formatCount(ids.length, lang)} ${t(ids.length === 1 ? "message" : "messages")}`;

    return <Confirm title={t("eraseTitle")} text={`${what}. ${t("eraseText")}`} yes="eraseYes" work={() => erase(ids)} />;
  }
  if (dialog.kind === "recall") {
    const {id} = dialog;
    const recall = () => ask("planner/recall", {mail: id}).then(() => showToast("recallAsked"));

    return <Confirm title={t("recall")} text={t("recallText")} yes="recall" work={recall} />;
  }
  if (dialog.kind === "create") {
    const {account, parent} = dialog;
    const inside = folders.find((folder) => folder.id === parent);
    const work = async (name: string) => {
      const {id} = await ask("folder/create", {account, parent, name});
      openFolder(id); // its name follows in the folder list a moment later
    };

    return <NameForm title={inside ? `${t("newSubfolder")}: ${folderName(inside, t)}` : t("newFolder")} start="" work={work} />;
  }

  const folder = "folder" in dialog && folders.find((entry) => entry.id === dialog.folder);
  if (!folder) return null;
  const {account, id} = folder;
  if (dialog.kind === "transfer") return <CopyFolder folder={folder} />;
  if (dialog.kind === "folder") return <FolderMenu folder={folder} />;
  if (dialog.kind === "place") return <PlaceFolder folder={folder} />;
  if (dialog.kind === "rename") {
    const parent = folderTree(folders.filter((entry) => entry.account === account), t).find((branch) => branch.folder.id === id)?.parent;

    return <NameForm title={t("renameFolder")} start={leafOf(folder)} work={(name) => ask("folder/rename", {account, id, parent, name})} />;
  }

  return (
    <Confirm
      title={`${t("deleteFolder")}: ${leafOf(folder)}`}
      text={`${accountName(accountOf(folder))}. ${t("deleteFolderText")}`}
      yes="deleteFolder"
      work={async () => {
        await ask("folder/delete", {account, id});
        if (getState().folder === id) openFolder("unified");
      }}
    />
  );
}
