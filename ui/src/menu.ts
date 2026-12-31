import {useSyncExternalStore} from "react";
import type {TextKey} from "./i18n";

// The right-click menu: one at a time, drawn by components/Menu.tsx.
export type MenuItem = {
  text: TextKey;
  label?: string; // shown instead of the text, such as a spelling suggestion
  keys?: string;
  hot?: boolean;
  sure?: boolean; // asks once more before it runs
  disabled?: boolean;
  run: () => void;
};
export type MenuEntry = MenuItem | "line";
export type Point = {clientX: number; clientY: number};
export type OpenMenu = {id: number; x: number; y: number; entries: MenuEntry[]; active: number; armed: number; onClose?: () => void};

let open: OpenMenu | null = null;
let count = 0;
const listeners = new Set<() => void>();

const change = (next: OpenMenu | null) => {
  open = next;
  listeners.forEach((listener) => listener());
};
const subscribe = (listener: () => void) => {
  listeners.add(listener);

  return () => void listeners.delete(listener);
};

export const useMenu = () => useSyncExternalStore(subscribe, () => open);

const usable = (entry: MenuEntry | undefined): entry is MenuItem => entry !== undefined && entry !== "line" && !entry.disabled;

// Leaves out what is false, and lines with nothing on one side.
export function openMenu(at: Point & {stopPropagation?: () => void}, entries: (MenuEntry | false | undefined)[], onClose?: () => void): void {
  at.stopPropagation?.();
  closeMenu();
  const kept: MenuEntry[] = [];
  for (const entry of entries) if (entry && (entry !== "line" || (kept.length > 0 && kept[kept.length - 1] !== "line"))) kept.push(entry);
  if (kept[kept.length - 1] === "line") kept.pop();
  if (kept.length > 0) change({id: ++count, x: at.clientX, y: at.clientY, entries: kept, active: -1, armed: -1, onClose});
  else onClose?.();
}

export function closeMenu(): void {
  if (!open) return;
  const {onClose} = open;
  change(null);
  onClose?.();
}

export function choose(index: number): void {
  const entry = open?.entries[index];
  if (!open || !usable(entry)) return;
  if (entry.sure && open.armed !== index) return change({...open, active: index, armed: index});
  const {onClose} = open;
  change(null);
  entry.run();
  onClose?.();
}

// While a menu is open it gets every key.
export function menuKey(key: string): boolean {
  if (!open) return false;
  const {entries, active} = open;
  const go = (from: number, by: number) => {
    for (let step = 0, at = from; step < entries.length; ++step, at += by) {
      const index = (at + entries.length) % entries.length;
      if (usable(entries[index])) return change({...open!, active: index, armed: -1});
    }
  };
  if (key === "Escape") closeMenu();
  else if (key === "ArrowDown") go(active + 1, 1);
  else if (key === "ArrowUp") go(active < 0 ? entries.length - 1 : active - 1, -1);
  else if (key === "Home") go(0, 1);
  else if (key === "End") go(entries.length - 1, -1);
  else if (key === "Enter" || key === " ") choose(active);

  return true;
}
