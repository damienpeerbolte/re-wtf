import {setFocus, type CrElement} from "@getcreact/creact";
import type {WebMenu} from "./bridge";
import {ask, failureOf} from "./host";
import {commands, firstKey} from "./commands";
import {dispatch} from "./mailWindow";
import {openMenu, type MenuEntry, type MenuItem, type Point} from "./menu";
import type {TextKey} from "./i18n";
import {getMail, hasMail, idsIn} from "./mailbox";
import {askErase, getState, openFolder, selectMail, setDialog, showFailure, toggleFavorite} from "./store";

type At = Point & {stopPropagation?: () => void};

const command = (text: TextKey, more: Partial<MenuItem> = {}): MenuItem => {
  const found = commands.find((one) => one.text === text)!;

  return {text, keys: firstKey(found), run: found.run, ...more};
};

export const copyItem = (text: TextKey, value: string): MenuItem => ({
  text, run: () => void navigator.clipboard.writeText(value).catch(showFailure),
});

export function mailMenu(at: At, id: number): void {
  if (!getState().selected.has(id)) selectMail(id, "single");
  if (!hasMail(id)) return;
  const mail = getMail(id);
  const {folders, accounts} = getState();
  const folder = folders.find((entry) => entry.id === mail.folder);
  const config = folder?.kind === "sent" ? accounts.find((account) => account.id === folder.account)?.config : undefined;
  const recalls = config?.signIn?.provider === "microsoft" && config.parts?.includes("recall");
  openMenu(at, [
    command("reply"), command("replyAll"), command("forward"), "line",
    command(mail.unread ? "doRead" : "doUnread"), command("doFlag"), command("doPin"), command("doLabel"), command("doSnooze"), "line",
    command("doArchive"), command("doMove"), command("doCopy"), command("steps"), "line",
    command("mailToTask"), command("mailToEvent"), command("addToProject"), command("toReceipts"), mail.address !== "" && copyItem("copyAddress", mail.address), "line",
    recalls && {text: "recall", run: () => setDialog({kind: "recall", id})},
    command("ignoreThread"), command("blockSender"), command("doJunk"), command("doDelete", {hot: true}),
  ]);
}

export function folderMenu(at: At, id: string): void {
  const {folders, settings} = getState();
  const folder = folders.find((entry) => entry.id === id);
  const own = folder?.kind === "custom";
  openMenu(at, [
    {text: "open", run: () => openFolder(id)}, command("doRefresh"), "line",
    ...(folder ? [
      {text: "newSubfolder", run: () => setDialog({kind: "create", account: folder.account, parent: id})} as const,
      own && {text: "renameFolder", run: () => setDialog({kind: "rename", folder: id})} as const,
      own && {text: "moveFolder", run: () => setDialog({kind: "place", folder: id})} as const,
      {text: settings.favorites.includes(id) ? "removeFavorite" : "addFavorite", run: () => toggleFavorite(id)} as const,
      {text: "copyFolderTo", run: () => setDialog({kind: "transfer", folder: id})} as const,
      getState().accounts.find((account) => account.id === folder.account)?.config.imap.protocol !== "pop3" &&
        {text: "importPst", run: () => void ask("files/importPst", {account: folder.account}).catch((error: unknown) => {
          if (failureOf(error).code !== "cancelled") showFailure(error);
        })} as const,
      {text: "serverFolders", run: () => setDialog({kind: "server", account: folder.account})} as const,
      "line" as const,
      (folder.kind === "trash" || folder.kind === "spam") && {text: "emptyThis", hot: true, run: () => askErase(idsIn(id))} as const,
      own && {text: "deleteFolder", hot: true, run: () => setDialog({kind: "drop", folder: id})} as const,
    ] : []),
  ]);
}

export function generalMenu(at: At): void {
  openMenu(at, [
    command("writeMail"), command("newEvent"), command("newContact"), command("newTask"), "line",
    command("doRefresh"), command("doUndo"), "line", command("settings"), command("panic"),
  ]);
}

// Cut and the rest are the keys you would press yourself, so undo and the limits of the field keep working.
export function textMenu(at: At, field: CrElement): void {
  const secret = field.getAttribute("type") === "password";
  const press = (text: TextKey, key: "x" | "c" | "v" | "a"): MenuItem => ({
    text, keys: `Ctrl+${key.toUpperCase()}`, run: () => {
      setFocus(field);
      dispatch({type: "text/key", key});
    },
  });
  setFocus(null); // the keys are for the menu
  openMenu(at, [!secret && press("cut", "x"), !secret && press("copy", "c"), press("paste", "v"), "line", press("selectAllText", "a")], () => setFocus(field));
}

const NAMES: Record<string, TextKey> = {
  undo: "undoText", redo: "redoText", cut: "cut", copy: "copy", paste: "paste", pasteAndMatchStyle: "pastePlain", selectAll: "selectAllText",
};
const KEYS: Record<string, string> = {undo: "Ctrl+Z", redo: "Ctrl+Y", cut: "Ctrl+X", copy: "Ctrl+C", paste: "Ctrl+V", pasteAndMatchStyle: "Ctrl+Shift+V", selectAll: "Ctrl+A"};

// The right click happened in the page, so the page also does the work.
export function webMenu(menu: WebMenu, openLink?: (url: string) => void): void {
  const answer = (item: number) => dispatch({type: menu.type, token: menu.token, item});
  const own = (name: string): MenuEntry[] => menu.items.filter((item) => item.name === name).map((item) => ({
    text: NAMES[name] ?? "copy", keys: KEYS[name], disabled: !item.enabled, run: () => answer(item.id),
  }));
  const safe = /^(https?|mailto):/i.test(menu.link);
  const mail = menu.type === "mail/menu";
  openMenu({clientX: menu.x, clientY: menu.y}, [
    ...menu.suggestions.map((word): MenuEntry => ({
      text: "copy", label: word, run: () => {
        dispatch({type: "editor/focus"});
        dispatch({type: "editor/send", message: {type: "text", value: word}});
      },
    })), "line",
    safe && openLink && {text: "followLink", run: () => openLink(menu.link)}, safe && copyItem("copyLink", menu.link), "line",
    ...own("undo"), ...own("redo"), "line",
    ...own("cut"), ...own("copy"), ...own("paste"), ...own("pasteAndMatchStyle"), ...own("selectAll"),
    mail && !menu.items.some((item) => item.name === "selectAll") && {text: "selectAllText", keys: KEYS.selectAll, run: () => dispatch({type: "mail/selectAll"})}, "line",
    ...(mail ? [command("reply"), command("replyAll"), command("forward"), "line" as const, command("print"), command("showSource")] : []),
  ], () => answer(-1));
}
