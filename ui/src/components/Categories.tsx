import {useState} from "react";
import {COLORS} from "../colors";
import {useText} from "../useText";
import {removeCategory, saveCategory, useStore} from "../store";
import type {Category, Color} from "../types";
import Button from "./Button";

function Item({category}: {category: Category}) {
  const t = useText();
  const {id, color} = category;
  const [name, setName] = useState(category.name);
  const [removing, setRemoving] = useState(false);
  const changed = name.trim() !== "" && name.trim() !== category.name;
  const rename = () => {
    if (changed) void saveCategory({id, name: name.trim(), color});
  };

  return (
    <div className="category">
      <input
        className="field-input category-name"
        value={name}
        onChange={(event) => setName(event.target.value ?? "")}
        onKeyDown={(event) => {
          if (event.key === "Enter") rename();
        }}
      />
      {(Object.keys(COLORS) as Color[]).map((option) => (
        <button
          key={option}
          className={`color${option === color ? " active" : ""}`}
          style={{backgroundColor: COLORS[option]}}
          onClick={() => void saveCategory({id, name: category.name, color: option})}
        />
      ))}
      {changed && <Button kind="main" onClick={rename}>{t("save")}</Button>}
      <Button kind={removing ? "hot" : "plain"} onClick={() => (removing ? void removeCategory(id) : setRemoving(true))}>
        {t(removing ? "sureRemove" : "removeYes")}
      </Button>
    </div>
  );
}

export default function Categories() {
  const t = useText();
  const categories = useStore((state) => state.categories);

  return (
    <div className="accounts">
      {categories.map((category) => <Item key={category.id} category={category} />)}
      <div className="setting-options">
        <Button onClick={() => void saveCategory({name: t("newCategory"), color: "gray"})}>{t("addCategory")}</Button>
      </div>
    </div>
  );
}
