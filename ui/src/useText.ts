import {translator, type Translate} from "./i18n";
import {useStore} from "./store";

export function useText(): Translate {
  const lang = useStore((state) => state.settings.lang);
  const tone = useStore((state) => state.settings.tone);

  return translator(lang, tone);
}
