import {colorOf} from "../colors";
import {getMail, hasMail, labelsOf} from "../mailbox";
import {useStore} from "../store";

// The categories of one or more mails: names in the reader, only colours in the list.
export default function Labels({mails, small}: {mails: readonly number[]; small?: boolean}) {
  const categories = useStore((state) => state.categories);
  useStore((state) => state.revision);
  const keywords = new Set(mails.filter(hasMail).flatMap((id) => labelsOf(getMail(id))));
  const shown = categories.filter((category) => keywords.has(category.keyword));
  if (shown.length === 0) return null;

  return (
    <div className="labels">
      {shown.map(({id, name, color}) =>
        small
          ? <div key={id} className="swatch" style={{backgroundColor: colorOf(color)}} />
          : (
            <div key={id} className="label">
              <div className="swatch" style={{backgroundColor: colorOf(color)}} />
              <span>{name}</span>
            </div>
          ))}
    </div>
  );
}
