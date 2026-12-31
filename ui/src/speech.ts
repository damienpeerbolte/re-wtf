// Reads mail aloud with a voice of Windows; nothing leaves the computer.
import {useSyncExternalStore} from "react";
import {ask} from "./host";
import {showFailure} from "./store";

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
