import {useEffect, useState} from "react";
import {ask} from "../host";

const known = new Map<string, Promise<string>>(); // by photo
let last: Promise<unknown> = Promise.resolve();

// One at a time, so that a long list does not hold up the rest.
const load = (photo: string) => {
  let src = known.get(photo);
  if (!src) {
    src = last.then(() => ask("photo/show", {data: photo})).then((shown) => shown.src, () => "");
    known.set(photo, src);
    last = src;
  }
  return src;
};

const initials = (name: string) => name.split(/\s+/).filter(Boolean).slice(0, 2).map((word) => [...word][0]!.toUpperCase()).join("");

export default function Face({name, photo, big}: {name: string; photo: string; big?: boolean}) {
  const [shown, setShown] = useState({photo: "", src: ""});
  useEffect(() => {
    if (!photo) return;
    let gone = false;
    void load(photo).then((src) => !gone && setShown({photo, src}));

    return () => {
      gone = true;
    };
  }, [photo]);
  const src = photo && shown.photo === photo ? shown.src : "";

  return (
    <div className={`people-face${big ? " people-face-big" : ""}`}>
      {src ? <img className={`people-photo${big ? " people-photo-big" : ""}`} src={src} /> : <span>{initials(name)}</span>}
    </div>
  );
}
