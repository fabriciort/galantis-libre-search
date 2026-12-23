# Project rules

They apply to any person or tool that changes this repository.

## Security

- No secrets or personal data in code, configuration, logs, tests or screenshots. Use made-up data.
- Programs are called with a list of arguments. Never use the shell.
- Search only runs simple actions without fields. The others belong to `galantis-libre-actions`, and everything that talks to it is in `src/core/action_service.*`.
- Files, network answers, socket messages and the output of other programs are not trusted: check type, size and time before using them.
- The user's files are only opened by the `thumbnailer`, never in the daemon or in the interface. The exception is the indexer, which reads the beginning of text files.
- Data folders are `0700` and files `0600`.
- Destructive actions ask for confirmation first.

## Performance

- Measure before and after changing opening, search, animation or index, with the same method and the same machine. It must not get worse.
- The reference measurements and the commands are in [docs/COMPOSITOR.md](docs/COMPOSITOR.md).

## Interface

- Every text a person reads goes through `tr`, `trn` or `trc`, in whole sentences, with American English as the source. Numbers, dates and sizes go through `src/core/i18n.h`.
- Errors in simple words, in every language: what happened and what to do.
- What people type (filters, commands, keywords) works in English and Portuguese in any language.
- The styles are called Elegant and Modern (Elegante and Moderno in Portuguese). The internal values `golden-gate` and `classic` do not change, because they are in the users' configuration.
- The product name and the package identifier are defined only in `CMakeLists.txt`. The code uses `identity.h`; packaging files use `@GALANTIS_SEARCH_PRODUCT@` and `@GALANTIS_SEARCH_PACKAGE@`.
- Space always types. The preview is on `Ctrl+Y`.

## Changes

- Every change goes through build, `ctest` and, if it touches memory or threads, the sanitizers (`-DGALANTIS_SEARCH_SANITIZE=ON`).
- A change of text updates the catalogs in `po/`. See [CONTRIBUTING.md](CONTRIBUTING.md).
- Update `CHANGELOG.md` and the document in `docs/` that describes what changed. Documents, comments and commit messages are in English; only `README.pt-BR.md` is in Portuguese.
- Plans, notes and internal reports stay out of the repository. `docs/` only has ARCHITECTURE, SECURITY, VISUAL, COMPOSITOR and the images.
- Documents are technical, direct and impersonal: what the program does, without promises or history.
- The glass belongs to the compositor. Its problems become issues there, not workarounds here.
