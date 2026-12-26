# Translating Dcord

Dcord's menus, in-game overlay and Control Center menu are available in English, Spanish, French, German, Italian, Brazilian Portuguese, Polish, Russian and Turkish. Chat messages are not translated, and PS5 notifications sent by Dcord stay in English for now.

Spanish came from Eric Trasancos Palmeiro. The other languages, and the Spanish texts added since, are machine translations that native speakers have not checked yet. Corrections are welcome.

## Correct a text

Translations are ordinary gettext `.po` files in `app/tools/i18n/po`, one per language.

1. Edit the `msgstr` line in the file for your language. A text editor or a tool such as Poedit works.
2. Run the script:

    ```sh
    python3 app/tools/i18n/gen.py
    ```

3. Open a pull request with the `.po` file and the files the script changed.

Keep these rules in mind:

- Texts marked `msgctxt "overlay"` or `msgctxt "menu"` (the Control Center menu) sit in narrow boxes and must stay short.
- Placeholders such as `{0}` must stay in the text.

## Add a language

For now, the texts of the interface (the menus) only work in languages written in Latin or Cyrillic letters, because of the fonts. This does not apply to chat messages.

1. Add a line at the end of `LANGUAGES` in `app/tools/i18n/gen.py`.
2. Create the new `.po` file:

    ```sh
    python3 app/tools/i18n/gen.py --update
    ```

3. Translate the new `.po` file.
4. Run the script again:

    ```sh
    python3 app/tools/i18n/gen.py
    ```

`make test` fails while a text is missing.

## Check that texts fit

This draws the app's screens on a Linux PC and lists texts that overlap, leave their box or leave the screen. Run `make -C app libs` once before the first time.

```sh
HUI_LANGUAGE=4 bash app/tools/host-snapshots.sh app/build/snapshots/4 all
```

The number is the language: 1 English, 2 Spanish, 3 French, 4 German, 5 Italian, 6 Brazilian Portuguese, 7 Polish, 8 Russian, 9 Turkish.

It covers the app only, not the in-game overlay or the Control Center menu. "0 problems" means everything drawn fits, but not every screen is drawn.

## Thank you

Thanks to Eric Trasancos Palmeiro ([tepaseointenso](https://github.com/tepaseointenso)) for the Spanish translation and for building the way texts are looked up ([#108](https://github.com/abhi245y/dcord/pull/108)).
