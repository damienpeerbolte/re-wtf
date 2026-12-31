// Reads mail aloud with a voice of Windows; nothing leaves the computer.
import {creactDocument, type CrElement} from "@getcreact/creact";
import {useEffect, useSyncExternalStore} from "react";
import {ask} from "./host";
import {getMail} from "./mailbox";
import {showFailure, useStore} from "./store";
import {useText} from "./useText";

const MAX = 20_000;
const DUTCH = /\b(de|het|een|en|van|ik|je|niet|is|dat|op|te|voor|met|zijn|wij|u)\b/gi;
const ENGLISH = /\b(the|a|and|of|i|you|not|is|that|on|to|for|with|are|we|it)\b/gi;

let reading: number | null = null;
const listeners = new Set<() => void>();
const set = (next: number | null) => {
  reading = next;
  listeners.forEach((listener) => listener());
};
const subscribe = (listener: () => void) => {
  listeners.add(listener);
  return () => void listeners.delete(listener);
};

export const useReading = () => useSyncExternalStore(subscribe, () => reading);

const languageOf = (text: string) => {
  const part = text.slice(0, 3000);
  return (part.match(DUTCH)?.length ?? 0) > (part.match(ENGLISH)?.length ?? 0) ? "nl" : "en";
};

export async function readAloud(mail: number, text: string): Promise<void> {
  const words = text.replace(/https?:\/\/\S+/g, " ").trim().slice(0, MAX);
  if (!words) return;
  set(mail);
  try {
    await ask("speech/start", {text: words, language: languageOf(words)});
  } catch (error) {
    if (reading === mail) showFailure(error);
  }
  if (reading === mail) set(null);
}

export function stopReading(): void {
  if (reading === null) return;
  set(null);
  void ask("speech/stop", undefined).catch(() => undefined);
}

// What is typed in a password field is never read.
function describe(element: CrElement): string {
  const secret = element.getAttribute("type") === "password";
  const label = element.closest(".field")?.querySelector(".field-label")?.innerText ?? element.closest(".setting")?.querySelector(".setting-title")?.innerText;
  const value = secret ? "" : String((element as {value?: unknown}).value ?? "");
  const own = element.getAttribute("aria-label") || element.title || element.innerText;

  return [label, own || value || element.placeholder].filter(Boolean).join(", ");
}

// Reads what gets the keyboard, the chosen mail and notices, when that is on in the settings.
export function useSpokenFocus(): void {
  const t = useText();
  const on = useStore((state) => state.settings.readFocus);
  const lang = useStore((state) => state.settings.lang);
  const current = useStore((state) => state.current);
  const toast = useStore((state) => state.toast);
  const say = (text: string, language: string) => {
    if (!on || reading !== null || !text.trim()) return;
    void ask("speech/start", {text: text.slice(0, 400), language}).catch(() => undefined);
  };

  useEffect(() => {
    if (!on) return;
    const onFocus = () => {
      const element = creactDocument.activeElement;
      if (element) say(describe(element), lang);
    };
    creactDocument.addEventListener("focusin", onFocus);

    return () => {
      creactDocument.removeEventListener("focusin", onFocus);
      if (reading === null) void ask("speech/stop", undefined).catch(() => undefined);
    };
  }, [on, lang]);
  useEffect(() => {
    if (!on || current === null) return;
    const mail = getMail(current);
    if (mail) say([mail.unread ? t("unread") : "", mail.from, mail.subject].filter(Boolean).join(", "), languageOf(mail.subject));
  }, [on, current]);
  useEffect(() => {
    if (toast) say([t(toast.text), toast.detail].filter(Boolean).join(", "), lang);
  }, [toast]);
}
