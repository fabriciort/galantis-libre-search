# Contributing

The rules for code are in [AGENTS.md](AGENTS.md), and how to build is in the [README](README.md#build).

## Translating

The texts are in `po/`, one file per language, in the usual `gettext` format. Any `.po` editor works. English is the source, and what is missing stays in English.

**Improving a language:** edit its file, such as `po/pt_BR.po`.

**Adding a language:** create the file with the name of the language, translate it and build. It appears in the preferences by itself.

```bash
msginit --no-translator --locale=fr -i po/search.pot -o po/fr.po
cmake -S . -B build && cmake --build build -j"$(nproc)"
ctest --test-dir build -R 'translations|texts' --output-on-failure
```

To see the result without installing:

```bash
GALANTIS_SEARCH_LOCALE_DIR=build/run-locale build/settings --language fr
GALANTIS_SEARCH_LOCALE_DIR=build/run-locale build/overlay --render-states /tmp/states --language fr
```

What to know:

- `{name}` is replaced by a value, and `@GALANTIS_SEARCH_PRODUCT@` by the name of the program. Keep them as they are; their place in the sentence is free.
- **`filter words`** and **`slash command`** are what people type, such as `/image`. Words are separated by `;`. The English and Portuguese ones always work.
- Say what happened and what to do, in simple words.
- The texts can be about 40% longer than in Portuguese. Look at both styles and at the preferences.

## Changing texts in the code

Use `tr("...")`, or `trn` for plurals and `trc` when the same word has two meanings. Write whole sentences with `{name}`, never pieces joined together. Then update the catalogs and translate what is new:

```bash
cmake --build build --target update-translations
```

The `texts` test fails when a text is missing from the template, has no Portuguese translation or was written directly in the interface. The other languages may be incomplete.
