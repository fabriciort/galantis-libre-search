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

## Releasing a version

An installed copy learns about a version from three things in its release: `update.json`, its signature `update.json.sig` and the pictures it uses.

1. Write the version in `CHANGELOG.md` and in `updates/X.Y.Z.json`, with its pictures in `updates/X.Y.Z/`.
2. Push the tag `vX.Y.Z`. The workflow builds the package, makes `update.json` and `install.sh`, and leaves everything in a draft.
3. Download the draft to an empty folder, check it, sign it and send the signature.
4. Publish the draft. The installed copies find it in their next check.

```bash
gh release download vX.Y.Z --dir release
openssl pkeyutl -sign -rawin -inkey KEY.pem -in release/update.json -out release/update.json.sig
build/make_update --check release
gh release upload vX.Y.Z release/update.json.sig
```

`make_update --check` uses the public key of the build, so it says whether the installed copies will accept the release. A release without the signature is not offered to anyone, and `install.sh` refuses it.

### The news

`updates/X.Y.Z.json` has the `version`, the date it was `published` and the `news` in each language, with `en_US` as the one for the languages that are missing. Each language has a `title` and up to 12 `notes`:

| Field | What it is |
|---|---|
| `kind` | `new`, `better` or `fixed` |
| `title` | The change, in a few words |
| `text` | What the person can do now, in one or two sentences |
| `picture` | Optional: a PNG, GIF or WebP of up to 8 MB, still or moving. 1184 × 666 fills the frame |

The notes with a picture have a page of their own. The others share the last one.

### The key

The releases are signed with an Ed25519 key. Its private part has a password and is never in the repository, on GitHub or in a build. The public part is `GALANTIS_SEARCH_UPDATE_KEY` in `CMakeLists.txt`. While it is empty, the updates are not in the package.

```bash
openssl genpkey -algorithm ed25519 -aes-256-cbc -out KEY.pem
openssl pkey -in KEY.pem -pubout -outform DER | tail -c 32 | od -An -tx1 | tr -d ' \n'
```

A lost key cannot be replaced from afar: the installed copies only trust the one they have, and the next version has to be installed by hand.
