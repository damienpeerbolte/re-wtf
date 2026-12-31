import {setFocus, type CrElement, type CrKeyboardEvent} from "@getcreact/creact";
import {useDeferredValue, useEffect, useMemo, useRef, useState} from "react";
import {commands, firstKey} from "../commands";
import {ask} from "../host";
import {shortDate, type Lang, type TextKey, type Translate} from "../i18n";
import {useText} from "../useText";
import {allMails, getMail, hasMail, labelFolder, personFolder} from "../mailbox";
import {setHole} from "../mailWindow";
import {accountName, accountOf, folderName} from "../names";
import {listOf, runStep} from "../organizer";
import {searchTest} from "../query";
import {getState, openFolder, revealMail, runSearch, setDialog, searchGmail, searchServer, setPalette, toggleFavorite, useStore} from "../store";
import type {Account, Contact} from "../types";
import {useNodeRect} from "../useNodeRect";

type Hit = {id: string; label: string; note?: string; run: () => void};
type Group = {title: TextKey; hits: Hit[]};

const MAX_HITS = 6;

type Person = [address: string, name: string];
type Found = {text: string; ids: number[]}; // mail the host found, and what it looked for

const NOTHING: Found = {text: "", ids: []};

// Everyone in your address books, then everyone who sent you mail.
function findPeople(contacts: readonly Contact[]): Person[] {
  const names = new Map<string, string>();
  for (const {emails, name} of contacts) {
    for (const email of emails) names.set(email.toLowerCase(), name || email);
  }
  for (const id of allMails()) {
    const {address, from} = getMail(id);
    if (address && !names.has(address)) names.set(address, from || address);
  }

  return [...names].sort((a, b) => a[1].localeCompare(b[1]));
}

const isGmail = ({config}: Account) => config.signIn?.provider === "google" || /\.(gmail|googlemail)\.com$/.test(config.imap.host);

function commandHits(t: Translate): Hit[] {
  const {selected, settings, folder} = getState();
  const hits = commands
    .filter((command) => !command.needsMail || selected.size > 0)
    .map((command, index): Hit => ({
      id: `command-${index}`,
      label: command.detail ? `${t(command.text)}: ${t(command.detail)}` : t(command.text),
      note: firstKey(command),
      run: command.run,
    }));
  if (getState().folders.some((entry) => entry.id === folder)) {
    const text = settings.favorites.includes(folder) ? "removeFavorite" : "addFavorite";
    hits.push({id: "favorite", label: t(text), run: () => toggleFavorite(folder)});
  }

  if (selected.size > 0) {
    for (const step of listOf(getState().lists, "step")) hits.push({id: `step-${step.id}`, label: `${t("step")}: ${step.data.name}`, run: () => runStep(step)});
  }

  return hits;
}

function search(query: string, found: Found, people: Person[], t: Translate, lang: Lang): Group[] {
  const words = query.toLowerCase().split(/\s+/).filter(Boolean);
  const matches = (text: string) => words.every((word) => text.includes(word));
  const pick = (hits: Hit[]) => hits.filter((hit) => matches(`${hit.label} ${hit.note ?? ""}`.toLowerCase())).slice(0, MAX_HITS);

  const groups: Group[] = [
    {title: "commands", hits: words.length === 0 ? commandHits(t) : pick(commandHits(t))},
  ];
  const searches = [
    ...listOf(getState().lists, "search").map(({id, data}): Hit => ({id: `search-${id}`, label: data.name, note: data.text, run: () => void runSearch(data.text, data.name)})),
    ...(words.length === 0 ? getState().settings.recent.map((text): Hit => ({id: `recent-${text}`, label: text, run: () => void runSearch(text)})) : []),
  ];
  const known = {title: "searches" as const, hits: words.length === 0 ? searches : pick(searches)};
  if (words.length === 0) groups.unshift(known);
  else groups.push(known);
  if (words.length > 0) {
    const ids = found.ids.filter(hasMail);
    const mails = ids.slice(0, MAX_HITS).map((id): Hit => {
      const mail = getMail(id);

      return {
        id: `mail-${id}`,
        label: `${mail.from || mail.address}: ${mail.subject || t("noSubject")}`,
        note: shortDate(mail.date, lang),
        run: () => revealMail(id),
      };
    });
    if (ids.length > 0) {
      mails.push({
        id: "mail-all",
        label: `${t("allResults")}: "${found.text}"`,
        note: `${ids.length}`,
        run: () => void runSearch(found.text),
      }, {id: "mail-save", label: `${t("saveSearch")}: "${found.text}"`, run: () => setDialog({kind: "search", text: found.text})});
    }
    for (const account of getState().accounts) {
      mails.push({
        id: `google-${account.id}`, label: `${t(isGmail(account) ? "searchGoogle" : "searchOnServer")}: "${query.trim()}"`, note: accountName(account),
        run: () => void (isGmail(account) ? searchGmail : searchServer)(account.id, query.trim()),
      });
    }
    groups.push(
      {title: "folders", hits: pick(getState().folders.map((folder) => ({
        id: folder.id, label: folderName(folder, t), note: accountName(accountOf(folder)), run: () => openFolder(folder.id),
      })))},
      {title: "categories", hits: pick(getState().categories.map(({name, keyword}) => ({
        id: `label-${keyword}`, label: name, run: () => openFolder(labelFolder(keyword)),
      })))},
      {title: "people", hits: pick(people.map(([address, name]) => ({
        id: `person-${address}`, label: name, note: address, run: () => openFolder(personFolder(address)),
      })))},
      {title: "mails", hits: mails},
    );
  }

  return groups.filter((group) => group.hits.length > 0);
}

export default function Palette() {
  const t = useText();
  const {lang, tone} = useStore((state) => state.settings);
  const [query, setQuery] = useState("");
  const [index, setIndex] = useState(0);
  const deferred = useDeferredValue(query);
  const [found, setFound] = useState(NOTHING);
  const [contacts, setContacts] = useState<readonly Contact[]>([]);
  const typed = deferred.trim() !== "";
  const people = useMemo(() => (typed ? findPeople(contacts) : []), [typed, contacts]);
  const groups = useMemo(() => search(deferred, found, people, t, lang), [deferred, found, people, lang, tone]);
  const hits = groups.flatMap((group) => group.hits);
  const input = useRef<CrElement>(null);
  const active = useRef<CrElement>(null);
  const panel = useNodeRect(setHole);

  useEffect(() => setFocus(input.current), []);
  useEffect(() => {
    let closed = false;
    ask("planner/load", {from: 0, to: 0}).then((planner) => !closed && setContacts(planner.contacts), () => undefined);

    return () => {
      closed = true;
    };
  }, []);
  useEffect(() => active.current?.scrollIntoView({block: "nearest"}), [index]);

  // The host searches the full text of all mail that is on this computer.
  useEffect(() => {
    const text = deferred.trim();
    if (text === "") return setFound(NOTHING);
    let stale = false;
    searchTest(text).then((test) => allMails().filter((id) => test(getMail(id)))).then((ids) => !stale && setFound({text, ids}), () => !stale && setFound(NOTHING));

    return () => {
      stale = true;
    };
  }, [deferred]);

  const run = (hit: Hit) => {
    setPalette(false);
    hit.run();
  };

  const onKeyDown = (event: CrKeyboardEvent) => {
    if (event.key === "Enter") {
      // Search with what is typed now, in case the list on screen is one keystroke behind.
      const latest = deferred === query ? hits : search(query, found, people, t, lang).flatMap((group) => group.hits);
      const hit = latest[Math.min(index, latest.length - 1)];
      if (hit) run(hit);
    } else if (event.key === "ArrowDown" || event.key === "ArrowUp") {
      const delta = event.key === "ArrowDown" ? 1 : -1;
      if (hits.length > 0) setIndex((index + delta + hits.length) % hits.length);
    } else return;
    event.preventDefault();
  };

  return (
    <>
      <div className="palette-away" onClick={() => setPalette(false)} />
      <div className="palette" ref={panel}>
        <input
          className="palette-input"
          ref={input}
          value={query}
          placeholder={t("search")}
          onChange={(event) => {
            setQuery(event.target.value ?? "");
            setIndex(0);
          }}
          onKeyDown={onKeyDown}
        />
        <div className="palette-hits">
          {groups.map((group) => (
            <div key={group.title} className="palette-group">
              <div className="palette-title"><span>{t(group.title)}</span></div>
              {group.hits.map((hit) => {
                const isActive = hit === hits[index];

                return (
                  <div key={hit.id} ref={isActive ? active : undefined} className={`hit${isActive ? " active" : ""}`} onClick={() => run(hit)}>
                    <span className="hit-label">{hit.label}</span>
                    {hit.note && <span className="hit-note">{hit.note}</span>}
                  </div>
                );
              })}
            </div>
          ))}
          {hits.length === 0 && <div className="palette-none"><span>{t("noHits")}</span></div>}
        </div>
      </div>
    </>
  );
}
