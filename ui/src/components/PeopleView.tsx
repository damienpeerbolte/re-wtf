import type {CrPointerEvent} from "@getcreact/creact";
import {useEffect, useMemo, useState} from "react";
import {useEscape} from "../escape";
import {addDays, clockText, HOUR} from "../dates";
import {ask, failureOf} from "../host";
import {errorKey, shortDate} from "../i18n";
import {allMails, getMail, personFolder} from "../mailbox";
import {openMenu} from "../menu";
import {copyItem} from "../menus";
import {writeMail} from "../compose";
import {canChange, duplicates, exportFile, importFile, mergeContacts, newContact, ofKind, saveContact, usePlanner} from "../planner";
import {changeSettings, openFolder, revealMail, setPending, setView, showFailure, showToast, useStore} from "../store";
import type {Collection, Contact, ContactFields, DirectoryPerson, Failure} from "../types";
import {useText} from "../useText";
import Button from "./Button";
import {nameOf} from "./EventForm";
import Field, {Row} from "./Field";
import Problems from "./Problems";
import Select from "./Select";

const SHOWN = 200; // rows; searching finds the rest
const RECENT = 5;

const nameFor = (contact: ContactFields) => contact.name || contact.company || contact.emails[0] || contact.phones[0] || "";
const favoriteKey = (contact: ContactFields) => contact.emails[0]?.toLowerCase() ?? contact.name;
const initials = (name: string) => name.split(/\s+/).filter(Boolean).slice(0, 2).map((word) => [...word][0]!.toUpperCase()).join("");
const listOf = (text: string) => text.split(/[,;\n]/).map((part) => part.trim()).filter(Boolean);

export default function PeopleView() {
  const t = useText();
  const pending = useStore((state) => state.pending);
  const favorites = useStore((state) => state.settings.favoritePeople);
  const today = addDays(Date.now(), 0);
  const planner = usePlanner(addDays(today, -90), addDays(today, 366));
  const [text, setText] = useState("");
  const [group, setGroup] = useState(""); // "*" favourites, "=" possible duplicates
  const [selected, setSelected] = useState<number | null>(null);
  const [editing, setEditing] = useState<{id?: number; collection: number; contact: ContactFields} | null>(null);
  useEscape(editing !== null, () => setEditing(null));
  const contacts = useMemo(() => [...(planner?.contacts ?? [])].sort((a, b) => nameFor(a).localeCompare(nameFor(b))), [planner]);
  const collections = ofKind(planner?.collections ?? [], "contacts");
  const target = collections.find(canChange);
  const groups = useMemo(() => [...new Set(contacts.flatMap((contact) => contact.groups))].sort(), [contacts]);
  const doubles = useMemo(() => duplicates(contacts), [contacts]);

  useEffect(() => {
    if (!planner || !pending?.contact || !target) return;
    setPending(null);
    setEditing({collection: target.id, contact: {...newContact(), ...pending.contact}});
  }, [planner, pending]);

  const words = text.toLowerCase().split(/\s+/).filter(Boolean);
  const found = contacts.filter((contact) => {
    if (group === "*" && !favorites.includes(favoriteKey(contact))) return false;
    if (group !== "" && group !== "*" && group !== "=" && !contact.groups.includes(group)) return false;
    const all = [contact.name, contact.company, contact.job, ...contact.emails, ...contact.phones].join(" ").toLowerCase();
    return words.every((word) => all.includes(word));
  });
  const open = contacts.find((contact) => contact.id === selected);

  const contactMenu = (event: CrPointerEvent, contact: Contact) => {
    const address = contact.emails[0];
    const key = favoriteKey(contact);
    const mine = favorites.includes(key);
    const can = canChange(collections.find((one) => one.id === contact.collection));
    openMenu(event, [
      {text: "open", run: () => setSelected(contact.id)},
      address !== undefined && {text: "mailTo", run: () => writeMail({to: [{name: contact.name, address}]})},
      address !== undefined && {text: "theirMail", run: () => openFolder(personFolder(address.toLowerCase()))},
      address !== undefined && copyItem("copyAddress", address), "line",
      {text: mine ? "removeFavorite" : "addFavorite", run: () => changeSettings({favoritePeople: mine ? favorites.filter((one) => one !== key) : [...favorites, key]})},
      {text: "doEdit", disabled: !can, run: () => setEditing({id: contact.id, collection: contact.collection, contact})}, "line",
      can && {text: "doDelete", hot: true, sure: true, run: () => void ask("planner/remove", {id: contact.id}).catch(showFailure)},
    ]);
  };

  if (editing) return <ContactForm key={editing.id ?? "new"} start={editing} collections={collections} onClose={() => setEditing(null)} />;

  return (
    <div className="calendar">
      <div className="cal-main">
        <div className="toolbar cal-toolbar">
          <Button kind="main" disabled={!target} onClick={() => target && setEditing({collection: target.id, contact: newContact()})}>{t("newContact")}</Button>
          <input className="field-input people-search" value={text} placeholder={t("find")} onChange={(event) => setText(event.target.value ?? "")} />
          <Button active={group === ""} onClick={() => setGroup("")}>{t("all")}</Button>
          <Button active={group === "*"} onClick={() => setGroup("*")}>{t("favorites")}</Button>
          {doubles.length > 0 && <Button active={group === "="} onClick={() => setGroup("=")}>{`${t("duplicates")} ${doubles.length}`}</Button>}
        </div>
        {groups.length > 0 && (
          <div className="people-groups">{groups.map((one) => <Button key={one} active={group === one} onClick={() => setGroup(one)}>{one}</Button>)}</div>
        )}
        <div className="scroller cal-list">
          {group === "=" ? doubles.map((same) => (
            <div key={same[0]!.id} className="planner-day">
              {same.map((contact) => <span key={contact.id}>{`${nameFor(contact)}  ${contact.emails.join(", ")}  ${contact.phones.join(", ")}`}</span>)}
              <div className="setting-options">
                <Button disabled={same.some((contact) => !canChange(collections.find((one) => one.id === contact.collection)))}
                  onClick={() => void mergeContacts(same).catch(showFailure)}>{t("merge")}</Button>
              </div>
            </div>
          )) : (
            <>
              {found.slice(0, SHOWN).map((contact) => (
                <button key={contact.id} className={`planner-line${contact.id === selected ? " people-open" : ""}`} onClick={() => setSelected(contact.id)} onContextMenu={(event) => contactMenu(event, contact)}>
                  <div className="people-face"><span>{initials(nameFor(contact))}</span></div>
                  <span className="planner-title">{nameFor(contact) || t("noTitle")}</span>
                  <span className="planner-note">{[contact.company, contact.emails[0]].filter(Boolean).join("  ")}</span>
                </button>
              ))}
              {found.length > SHOWN && <span className="form-hint">{t("moreHits")}</span>}
              {planner && found.length === 0 && <span className="empty">{t(text ? "noHits" : "plannerEmpty")}</span>}
              {text.trim().length > 2 && <Directory text={text.trim()} onKeep={(contact) => target && setEditing({collection: target.id, contact})} />}
            </>
          )}
        </div>
      </div>
      <div className="cal-side people-side">
        {open ? (
          <Card key={open.id} contact={open} events={planner!.events.filter((event) => event.people.some((one) => open.emails.some((email) => email.toLowerCase() === one.address.toLowerCase())))}
            favorite={favorites.includes(favoriteKey(open))}
            onEdit={canChange(collections.find((one) => one.id === open.collection)) ? () => setEditing({id: open.id, collection: open.collection, contact: open}) : undefined} />
        ) : (
          <>
            <Problems part="contacts" />
            <div className="cal-actions">
              <Button disabled={!target} onClick={() => target && void importFile(target.id)}>{t("importContacts")}</Button>
              {collections.map((one) => (
                <SaveBook key={one.id} collection={one} />
              ))}
            </div>
          </>
        )}
      </div>
    </div>
  );
}

function SaveBook({collection}: {collection: Collection}) {
  const t = useText();
  const accounts = useStore((state) => state.accounts);

  return (
    <div className="cal-line-box">
      <span className="cal-line-name">{nameOf(collection, accounts, t("thisComputer"))}</span>
      <div className="setting-options">
        <Button onClick={() => void exportFile({collection: collection.id})}>{t("saveVcf")}</Button>
        <Button onClick={() => void exportFile({collection: collection.id, csv: true})}>{t("saveCsv")}</Button>
      </div>
    </div>
  );
}

function Card({contact, events, favorite, onEdit}: {
  contact: Contact; events: readonly {id: number; title: string; start: number; end: number; allDay: boolean}[]; favorite: boolean; onEdit?: () => void;
}) {
  const t = useText();
  const lang = useStore((state) => state.settings.lang);
  const count = useStore((state) => state.unread); // new mail
  const favorites = useStore((state) => state.settings.favoritePeople);
  const addresses = contact.emails.map((email) => email.toLowerCase());
  const mails = useMemo(() => {
    const last: {id: number; subject: string; date: number}[] = [];
    for (const id of allMails()) {
      const mail = getMail(id);
      if (!addresses.includes(mail.address.toLowerCase())) continue;
      last.push(mail); // newest first already
      if (last.length === RECENT) break;
    }
    return last;
  }, [contact, count]);
  const now = Date.now();
  const next = events.filter((event) => event.end >= now).slice(0, RECENT);
  const past = events.filter((event) => event.end < now).slice(-RECENT).reverse();
  const key = favoriteKey(contact);

  return (
    <div className="people-card">
      <div className="people-face people-face-big"><span>{initials(nameFor(contact))}</span></div>
      <span className="settings-sub">{nameFor(contact)}</span>
      {(contact.job || contact.company) && <span>{[contact.job, contact.company].filter(Boolean).join(", ")}</span>}
      {contact.emails.map((email) => (
        <div key={email} className="people-email">
          <span className="reader-address">{email}</span>
          <Button onClick={() => writeMail({to: [{name: contact.name, address: email}]})}>{t("mailTo")}</Button>
          <Button onClick={() => openFolder(personFolder(email.toLowerCase()))}>{t("theirMail")}</Button>
        </div>
      ))}
      {contact.phones.map((phone) => <span key={phone}>{phone}</span>)}
      {contact.address && <span>{contact.address}</span>}
      {contact.birthday && <span>{`${t("birthday")}: ${contact.birthday}`}</span>}
      {contact.groups.length > 0 && <span className="form-hint">{contact.groups.join(", ")}</span>}
      {contact.note && <span className="cal-body">{contact.note}</span>}
      <div className="setting-options">
        <Button active={favorite} onClick={() => changeSettings({favoritePeople: favorite ? favorites.filter((one) => one !== key) : [...favorites, key]})}>{t("favorite")}</Button>
        {onEdit && <Button onClick={onEdit}>{t("edit")}</Button>}
        {contact.emails[0] && (
          <Button onClick={() => {
            setPending({event: {people: [{name: contact.name, address: contact.emails[0]!}]}});
            setView("calendar");
          }}>{t("newEvent")}</Button>
        )}
      </div>
      {mails.length > 0 && <span className="planner-date">{t("recentMail")}</span>}
      {mails.map((mail) => (
        <button key={mail.id} className="planner-line" onClick={() => revealMail(mail.id)}>
          <span className="planner-title">{mail.subject || t("noSubject")}</span>
          <span className="planner-note">{shortDate(mail.date, lang)}</span>
        </button>
      ))}
      {next.length + past.length > 0 && <span className="planner-date">{t("calendar")}</span>}
      {[...next, ...past].map((event) => (
        <div key={`${event.id}-${event.start}`} className="planner-line">
          <span className="planner-title">{event.title || t("noTitle")}</span>
          <span className="planner-note">{`${shortDate(event.start, lang)}${event.allDay || event.end - event.start >= 24 * HOUR ? "" : ` ${clockText(event.start)}`}`}</span>
        </div>
      ))}
    </div>
  );
}

// The address book of the organisation is asked on the server, only when you press the button.
function Directory({text, onKeep}: {text: string; onKeep: (contact: ContactFields) => void}) {
  const t = useText();
  const accounts = useStore((state) => state.accounts).filter(({config}) => config.signIn);
  const [found, setFound] = useState<{text: string; items: DirectoryPerson[]} | null>(null);
  const [busy, setBusy] = useState(false);
  if (accounts.length === 0) return null;

  const search = async () => {
    setBusy(true);
    const answers = await Promise.allSettled(accounts.map(({id}) => ask("planner/search", {account: id, text})));
    const items = answers.flatMap((answer) => (answer.status === "fulfilled" ? answer.value.items : []));
    const failed = answers.find((answer) => answer.status === "rejected");
    if (failed && items.length === 0) showFailure(failed.reason);
    else setFound({text, items});
    setBusy(false);
  };

  return (
    <div className="planner-day">
      <span className="planner-date">{t("directory")}</span>
      {found?.text === text ? (
        <>
          {found.items.map((person) => (
            <div key={person.address || person.name} className="planner-line">
              <span className="planner-title">{person.name || person.address}</span>
              <span className="planner-note">{[person.job, person.address].filter(Boolean).join("  ")}</span>
              {person.address && <Button onClick={() => writeMail({to: [person]})}>{t("mailTo")}</Button>}
              <Button onClick={() => onKeep({...newContact(), name: person.name, job: person.job, emails: person.address ? [person.address] : [], phones: person.phone ? [person.phone] : []})}>{t("add")}</Button>
            </div>
          ))}
          {found.items.length === 0 && <span className="form-hint">{t("noHits")}</span>}
        </>
      ) : <div className="setting-options"><Button disabled={busy} onClick={() => void search()}>{t("searchDirectory")}</Button></div>}
    </div>
  );
}

function ContactForm({start, collections, onClose}: {start: {id?: number; collection: number; contact: ContactFields}; collections: readonly Collection[]; onClose: () => void}) {
  const t = useText();
  const accounts = useStore((state) => state.accounts);
  const [contact, setContact] = useState(start.contact);
  const [emails, setEmails] = useState(contact.emails.join(", "));
  const [phones, setPhones] = useState(contact.phones.join(", "));
  const [groups, setGroups] = useState(contact.groups.join(", "));
  const [collection, setCollection] = useState(start.collection);
  const [problem, setProblem] = useState<Failure | null>(null);
  const [sure, setSure] = useState(false);
  const change = (next: Partial<ContactFields>) => setContact({...contact, ...next});
  const full = {...contact, emails: listOf(emails), phones: listOf(phones), groups: listOf(groups)};
  const badDate = contact.birthday !== "" && !/^(\d{4}|-)-\d{2}-\d{2}$/.test(contact.birthday);
  const run = async (work: () => Promise<unknown>) => {
    try {
      await work();
      onClose();
    } catch (error) {
      setProblem(failureOf(error));
    }
  };

  return (
    <div className="settings">
      <div className="settings-head">
        <span className="list-title">{t(start.id === undefined ? "newContact" : "edit")}</span>
        <Button onClick={onClose}>{t("back")}</Button>
      </div>
      {problem && <div className="form-problem"><span className="form-problem-title">{t(errorKey(problem.code))}</span></div>}
      <div className="form-part">
        <Field label={t("name")} value={contact.name} autoFocus={start.id === undefined} onChange={(name) => change({name})} />
        <Field label={t("emails")} value={emails} placeholder={t("severalHint")} onChange={setEmails} />
        <Field label={t("phones")} value={phones} placeholder={t("severalHint")} onChange={setPhones} />
        <Field label={t("company")} value={contact.company} onChange={(company) => change({company})} />
        <Field label={t("job")} value={contact.job} onChange={(job) => change({job})} />
        <Field label={t("postal")} value={contact.address} onChange={(address) => change({address})} />
        <Field label={t("birthday")} value={contact.birthday} placeholder="1990-05-31" onChange={(birthday) => change({birthday})} />
        <Field label={t("groups")} value={groups} placeholder={t("severalHint")} onChange={setGroups} />
        <Row label={t("fieldText")}><textarea className="field-input organize-text" value={contact.note} onChange={(event) => change({note: event.target.value ?? ""})} /></Row>
        {start.id === undefined && (
          <Row label={t("savedIn")}>
            <Select value={collection} options={collections.filter(canChange).map((one) => [one.id, nameOf(one, accounts, t("thisComputer"))] as const)} onChange={setCollection} />
          </Row>
        )}
      </div>
      <div className="setting-options">
        <Button kind="main" disabled={badDate || nameFor(full) === ""} onClick={() => void run(() => saveContact(collection, full, start.id).then(() => showToast("saved", nameFor(full))))}>{t("save")}</Button>
        {start.id !== undefined && <Button kind="hot" onClick={() => (sure ? void run(() => ask("planner/remove", {id: start.id!})) : setSure(true))}>{t(sure ? "reallyDelete" : "doDelete")}</Button>}
      </div>
    </div>
  );
}
