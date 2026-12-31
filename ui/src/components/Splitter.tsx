import type {CrPointerEvent} from "@getcreact/creact";
import {useRef} from "react";

type Props = {
  pane: "right" | "bottom";
  size: number; // of what is before it
  usual: number; // a double click goes back to this
  range: () => [min: number, max: number]; // asked while dragging, as the window can change
  onSize: (size: number) => void;
};

export default function Splitter({pane, size, usual, range, onSize}: Props) {
  const start = useRef<{pointer: number; size: number} | null>(null);
  const position = (event: CrPointerEvent) => (pane === "right" ? event.clientX : event.clientY);
  const go = (wanted: number) => {
    const [min, max] = range();
    const next = Math.round(Math.max(min, Math.min(max, wanted)));
    if (next !== size) onSize(next);
  };

  const onPointerDown = (event: CrPointerEvent) => {
    event.currentTarget.setPointerCapture(event.pointerId);
    start.current = {pointer: position(event), size};
  };
  const onPointerMove = (event: CrPointerEvent) => {
    if (start.current) go(start.current.size + position(event) - start.current.pointer);
  };
  const stop = () => {
    start.current = null;
  };

  return (
    <div
      className={`splitter splitter-${pane}`}
      onPointerDown={onPointerDown}
      onPointerMove={onPointerMove}
      onPointerUp={stop}
      onPointerCancel={stop}
      onDoubleClick={() => go(usual)}
    />
  );
}
