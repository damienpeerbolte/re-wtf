import {CrResizeObserver, getNodeRect, type CrElement} from "@getcreact/creact";
import {useEffect, useRef} from "react";
import type {Rect} from "./bridge";

// Reports where an element is, again after every size change, and null once it is gone.
export function useNodeRect(report: (rect: Rect | null) => void) {
  const ref = useRef<CrElement>(null);

  useEffect(() => {
    const node = ref.current;
    if (!node) return;

    const measure = () => {
      const rect = getNodeRect(node);
      if (rect) report({x: rect.x, y: rect.y, width: rect.w, height: rect.h});
    };
    const observer = new CrResizeObserver(measure);
    observer.observe(node);
    window.addEventListener("resize", measure);

    return () => {
      observer.disconnect();
      window.removeEventListener("resize", measure);
      report(null);
    };
  }, [report]);

  return ref;
}
