import {SNOOZED, tabOf} from "./mailbox";
import {errorKey, formatCount, type Lang, type Translate} from "./i18n";
import {allMails, getMail, labelOf, personOf, searchOf, UNIFIED} from "./mailbox";
import {getState} from "./store";
import type {Account, AccountStatus, Folder} from "./types";

export const folderName = (folder: Folder, t: Translate) => (folder.kind === "custom" ? folder.name : t(folder.kind));

export const accountName = (account: Account | undefined) => account?.config.address ?? "";
export const accountOf = (folder: Pick<Folder, "account">) => getState().accounts.find((account) => account.id === folder.account);

export function titleOf(id: string, t: Translate): string {
  if (id === UNIFIED) return t("unified");
  if (id === SNOOZED) return t("snoozed");
  const person = personOf(id);
  if (person !== null) {
    const known = allMails().find((mail) => getMail(mail).address === person);

    return known === undefined ? person : getMail(known).from || person;
  }
  const tab = tabOf(id);
  if (tab) return t(tab.tab);
  const label = labelOf(id);
  if (label !== null) return getState().categories.find((category) => category.keyword === label)?.name ?? label;
  const folder = getState().folders.find((entry) => entry.id === id);

  return searchOf(id) ?? (folder ? folderName(folder, t) : "");
}

export function statusText(status: AccountStatus | undefined, t: Translate, lang: Lang): string {
  if (!status) return t("statusConnecting");
  switch (status.state) {
    case "paused": return t("statusPaused");
    case "connecting": return t("statusConnecting");
    case "ready": return t("statusReady");
    case "syncing": return `${t("statusSyncing")} ${formatCount(status.done, lang)} / ${formatCount(status.total, lang)}`;
    default: return t(errorKey(status.code));
  }
}

export type Branch = {folder: Folder; label: string; depth: number; parent?: string; hasChildren: boolean};

const SEPARATOR = "/"; // the host uses this whatever the server does

// Folders in the order to show them, each below the folder it is in.
export function folderTree(folders: readonly Folder[], t: Translate): Branch[] {
  const byName = new Map(folders.map((folder) => [folder.name, folder]));
  const parentOf = (folder: Folder) =>
    folder.kind === "custom" ? byName.get(folder.name.slice(0, Math.max(0, folder.name.lastIndexOf(SEPARATOR)))) : undefined;
  const children = new Map<string | undefined, Folder[]>();
  for (const folder of folders) {
    const parent = parentOf(folder)?.id;
    children.set(parent, [...(children.get(parent) ?? []), folder]);
  }
  const under = (parent: Folder | undefined, depth: number): Branch[] =>
    (children.get(parent?.id) ?? []).flatMap((folder) => [
      {
        folder,
        label: parent && folder.name.startsWith(parent.name + SEPARATOR) ? folder.name.slice(parent.name.length + 1) : folderName(folder, t),
        depth,
        parent: parent?.id,
        hasChildren: children.has(folder.id),
      },
      ...under(folder, depth + 1),
    ]);

  return under(undefined, 0);
}

const KB = 1024;

export const fileSize = (bytes: number): string =>
  bytes < KB ? `${bytes} B` : bytes < KB * KB ? `${Math.round(bytes / KB)} KB` : `${(bytes / KB / KB).toFixed(1)} MB`;
