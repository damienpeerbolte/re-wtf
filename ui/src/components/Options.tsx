import Button from "./Button";
import {Row} from "./Field";

export default function Options<T>({label, value, options, onChange}: {
  label: string; value: T; options: (readonly [T, string])[]; onChange: (value: T) => void;
}) {
  return (
    <Row label={label}>
      <div className="setting-options">
        {options.map(([option, text]) => (
          <Button key={text} active={option === value} onClick={() => onChange(option)}>{text}</Button>
        ))}
      </div>
    </Row>
  );
}
