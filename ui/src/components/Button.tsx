import type {ReactNode} from "react";

type Props = {
  children: ReactNode;
  onClick: () => void;
  keys?: string;
  kind?: "plain" | "main" | "hot";
  active?: boolean;
  disabled?: boolean;
};

// creact 1.0.0 loses clicks on text directly inside a button, so the label is always in a span.
export default function Button({children, onClick, keys, kind = "plain", active, disabled}: Props) {
  return (
    <button className={`btn btn-${kind}${active ? " active" : ""}`} disabled={disabled} onClick={onClick}>
      <span className="btn-label">{children}</span>
      {keys && <span className="keys">{keys}</span>}
    </button>
  );
}
