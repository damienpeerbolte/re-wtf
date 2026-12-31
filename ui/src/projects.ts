import {ask} from "./host";
import {allMails, getMail, hasMail} from "./mailbox";
import {listOf, saveItem} from "./organizer";
import {getState, revealMail, setPending, setView, showFailure, showToast} from "./store";
import type {Attachment, Card, Mail, NewCard, Note, PlannerEvent, Project, Task} from "./types";

export const mailCard = (mail: Mail): NewCard =>
  ({type: "mail", id: mail.id, title: mail.subject, detail: mail.from || mail.address, date: mail.date, address: mail.address});
export const fileCard = (file: Attachment, mail: Mail): NewCard => ({...mailCard(mail), type: "file", title: file.name, subject: mail.subject});
export const eventCard = (event: PlannerEvent): NewCard => ({type: "event", id: event.id, title: event.title, detail: event.place, date: event.start});
export const taskCard = (task: Task): NewCard => ({type: "task", id: task.id, title: task.title, detail: "", date: task.due});
export const noteCard = (id: number, note: Note): NewCard =>
  ({type: "note", id, title: note.text.trim().split("\n")[0]!.slice(0, 80), detail: "", date: note.updated});

const same = (a: NewCard, b: NewCard) => a.type === b.type && a.id === b.id && (a.type !== "file" || a.title === b.title);

export const projectsOf = () => [...listOf(getState().lists, "project")].sort((a, b) => b.data.updated - a.data.updated);

export async function addCards(id: number, cards: readonly NewCard[]): Promise<void> {
  const project = projectsOf().find((one) => one.id === id);
  if (!project) return;
  const {data} = project;
  const fresh = cards.filter((card) => !data.cards.some((mine) => same(mine, card)));
  let key = Math.max(0, ...data.cards.map((card) => card.key));
  await saveProject(id, {...data, cards: [...data.cards, ...fresh.map((card): Card => ({...card, key: ++key, column: 0}))]});
  showToast("addedToProject", data.name);
}

export const newProject = (name: string) => saveItem("project", {name, color: "pink", updated: Date.now(), cards: []});
export const saveProject = (id: number, data: Project) => saveItem("project", {...data, updated: Date.now()}, id);

// Puts a card in a column, before the card with key `before` or at the end.
export function moveCard(cards: readonly Card[], key: number, column: number, before: number | null): Card[] {
  const card = cards.find((one) => one.key === key);
  if (!card || before === key) return [...cards];
  const rest = cards.filter((one) => one.key !== key);
  const at = before === null ? -1 : rest.findIndex((one) => one.key === before);
  rest.splice(at < 0 ? rest.length : at, 0, {...card, column});

  return rest;
}

// Mail that went to another folder can have another number there.
function mailOf(card: Card): Mail | null {
  const subject = card.type === "file" ? card.subject : card.title;
  const right = (mail: Mail) => mail.date === card.date && mail.address === card.address && mail.subject === subject;
  if (hasMail(card.id) && right(getMail(card.id))) return getMail(card.id);
  const id = allMails().find((one) => right(getMail(one)));

  return id === undefined ? null : getMail(id);
}

export async function openCard(card: Card): Promise<void> {
  if (card.type === "event") {
    setPending({at: card.date});
    setView("calendar");
  } else if (card.type === "task") {
    setPending({taskId: card.id});
    setView("tasks");
  } else if (card.type === "note") {
    setPending({noteId: card.id});
    setView("notes");
  } else {
    const mail = mailOf(card);
    if (!mail) showToast("cardGone");
    else if (card.type === "mail") revealMail(mail.id);
    else {
      try {
        const file = (await ask("mail/body", {id: mail.id})).attachments.find(({name}) => name === card.title);
        if (file) await ask("attachment/open", {id: file.id});
        else revealMail(mail.id); // it is inside a sealed mail
      } catch (error) {
        showFailure(error);
      }
    }
  }
}
