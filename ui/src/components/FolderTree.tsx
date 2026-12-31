import {writeMail} from "../compose";
import {formatCount} from "../i18n";
import {useText} from "../useText";
import {SNOOZED, UNIFIED} from "../mailbox";
import {openMenu} from "../menu";
import {folderMenu} from "../menus";
import {listOf, removeItem} from "../organizer";
import {accountName, accountOf, folderName, folderTree, statusText, type Branch} from "../names";
import {editAccount, isFolded, openFolder, refresh, runSearch, setDialog, setView, showFailure, toggleCollapsed, toggleFolded, useStore} from "../store";
import type {Folder} from "../types";
import Button from "./Button";

type ItemProps = {id: string; name: string; note?: string; depth?: number; folded?: boolean; menu?: boolean};

const INDENT = 14;
const MAX_DEPTH = 5; // deeper folders stay readable in the narrow tree

// folded: undefined when there is nothing below it.
function Item({id, name, note, depth = 0, folded, menu}: ItemProps) {
  const active = useStore((state) => state.view === "mail" && state.folder === id);
  const unread = useStore((state) => state.unread[id]);
  const lang = useStore((state) => state.settings.lang);

  return (
    <div className={`folder${active ? " active" : ""}`} onContextMenu={(event) => folderMenu(event, id)}>
      <button className="folder-open" style={{paddingLeft: 16 + Math.min(depth, MAX_DEPTH) * INDENT}} onClick={() => openFolder(id)}>
        <span className="folder-name">{name}</span>
        {note && <span className="folder-note">{note}</span>}
        {unread > 0 && <span className="folder-count">{formatCount(unread, lang)}</span>}
      </button>
      {folded !== undefined && <button className="folder-button" onClick={() => toggleFolded(id)}><span>{folded ? "+" : "−"}</span></button>}
      {menu && active && <button className="folder-button" onClick={() => setDialog({kind: "folder", folder: id})}><span>...</span></button>}
    </div>
  );
}

function Status({id}: {id: number}) {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const status = useStore((state) => state.statuses[id]);

  return (
    <button className={`tree-status status-${status?.state ?? "connecting"}`} onClick={() => editAccount(id)}>
      <span>{statusText(status, t, lang)}</span>
    </button>
  );
}

export default function FolderTree() {
  const view = useStore((state) => state.view);
  const t = useText();
  const settings = useStore((state) => state.settings);
  const lang = settings.lang;
  const open = useStore((state) => state.outbox.filter((item) => item.state !== "sent").length);
  const searches = listOf(useStore((state) => state.lists), "search");
  const {favorites, collapsed} = settings;
  const accounts = useStore((state) => state.accounts);
  const folders = useStore((state) => state.folders);
  const favoriteFolders = favorites
    .map((id) => folders.find((folder) => folder.id === id))
    .filter((folder): folder is Folder => folder !== undefined);

  // Leaves out what is below a folded folder.
  const visible = (branches: Branch[]) => {
    const gone = new Set<string>();

    return branches.filter(({folder, parent}) => {
      if (parent === undefined || (!gone.has(parent) && !isFolded(settings, parent))) return true;
      gone.add(folder.id);

      return false;
    });
  };

  if (accounts.length === 0) return <div className="tree" style={{width: settings.treeWidth}} />;

  return (
    <div className="tree" style={{width: settings.treeWidth}}>
      <div className="tree-write"><Button kind="main" keys="Ctrl+N" onClick={() => writeMail()}>{t("writeMail")}</Button></div>
      <Item id={UNIFIED} name={t("unified")} />
      <Item id={SNOOZED} name={t("snoozed")} />
      <div className={`folder${view === "outbox" || view === "compose" ? " active" : ""}`}>
        <button className="folder-open" style={{paddingLeft: 16}} onClick={() => setView("outbox")}>
          <span className="folder-name">{t("outbox")}</span>
          {open > 0 && <span className="folder-count">{formatCount(open, lang)}</span>}
        </button>
      </div>
      {(["calendar", "people", "tasks", "notes", "projects", "receipts", "wrapped"] as const).map((place) => (
        <div key={place} className={`folder${view === place ? " active" : ""}`}>
          <button className="folder-open" style={{paddingLeft: 16}} onClick={() => setView(place)}><span className="folder-name">{t(place)}</span></button>
        </div>
      ))}

      <div className={`folder${view === "organize" ? " active" : ""}`}>
        <button className="folder-open" style={{paddingLeft: 16}} onClick={() => setView("organize")}><span className="folder-name">{t("organize")}</span></button>
      </div>

      {searches.length > 0 && <div className="tree-head"><span>{t("savedSearches")}</span></div>}
      {searches.map(({id, data}) => (
        <div key={id} className="folder" onContextMenu={(event) => openMenu(event, [
          {text: "open", run: () => void runSearch(data.text, data.name)},
          {text: "removeSearch", hot: true, sure: true, run: () => void removeItem(id).catch(showFailure)},
        ])}>
          <button className="folder-open" style={{paddingLeft: 16}} onClick={() => void runSearch(data.text, data.name)}><span className="folder-name">{data.name}</span></button>
        </div>
      ))}

      {favoriteFolders.length > 0 && <div className="tree-head"><span>{t("favorites")}</span></div>}
      {favoriteFolders.map((folder) => (
        <Item key={folder.id} id={folder.id} name={folderName(folder, t)} note={accountName(accountOf(folder))} />
      ))}

      {accounts.map((account) => {
        const closed = collapsed.includes(String(account.id));

        return (
          <div key={account.id} className="tree-account">
            <button className="tree-head" onClick={() => toggleCollapsed(account.id)} onContextMenu={(event) => openMenu(event, [
              {text: "newFolder", run: () => setDialog({kind: "create", account: account.id})},
              {text: "serverFolders", run: () => setDialog({kind: "server", account: account.id})},
              {text: "doRefresh", keys: "F5", run: refresh},
              "line",
              {text: "editAccount", run: () => editAccount(account.id)},
            ])}>
              <span className="tree-toggle">{closed ? "+" : "−"}</span>
              <span className="tree-title">{accountName(account)}</span>
            </button>
            <Status id={account.id} />
            {!closed && visible(folderTree(folders.filter((folder) => folder.account === account.id), t)).map(({folder, label, depth, hasChildren}) => (
              <Item
                key={folder.id} id={folder.id} name={label} depth={depth} menu
                folded={hasChildren ? isFolded(settings, folder.id) : undefined}
              />
            ))}
          </div>
        );
      })}
    </div>
  );
}
