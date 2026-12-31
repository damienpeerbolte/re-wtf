import {useEffect} from "react";

const open: (() => void)[] = [];

// While active, Escape runs close instead of leaving the whole screen. The last one opened goes first.
export function useEscape(active: boolean, close: () => void): void {
  useEffect(() => {
    if (!active) return;
    open.push(close);

    return () => {
      open.splice(open.lastIndexOf(close), 1);
    };
  });
}

export function closeInner(): boolean {
  const close = open[open.length - 1];
  close?.();

  return close !== undefined;
}
