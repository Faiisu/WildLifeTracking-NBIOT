# Repository Instructions for AI Coding Agents

Read [`docs-obsidian/AI_CODING_GUIDE.md`](docs-obsidian/AI_CODING_GUIDE.md) before changing code.
It is the repository source of truth for dependencies, initialization order,
Kconfig ownership, build commands, and hardware-only verification boundaries.

## Required workflow

1. Before adding any file or code, inspect the existing folder structure and
   choose the correct location for the change. Create or adjust directories
   first when needed, keep related files together, and follow the application's
   existing layout and build/runtime requirements.
2. Inspect existing functions and features before adding code: check whether the
   task can be implemented inside an existing function first; if a new function
   would replace an old function or feature, evaluate adapting the old one
   first, and remove any superseded or unused functions, declarations, and build
   references.
3. Work within one Zephyr application directory at a time. Read that app's
   `CMakeLists.txt`, `Kconfig`, `prj.conf`, `sample.yaml`, and `src/main.c`.
4. Exercise folders may contain intentional gaps. Compare with the matching
   `_sol` folder.
5. Target nRF Connect SDK v3.3.0, pinned in `cell-fund.yml`.
6. Preserve modem initialization and asynchronous event/semaphore ordering.
7. Preserve GPS-first radio sequencing in tracker code.
8. Define new tunables in application `Kconfig`; select defaults in `prj.conf`.
9. Keep socket and MQTT buffers length-aware, check all return values, and clean
   up sockets/DNS allocations on errors.
10. Never commit real certificates, passwords, PSKs, or private keys.
11. Build the changed app with an allowed slash-qualified board target and
   report which hardware/network behavior remains untested.

Do not assume cJSON exists; the firmware builds JSON with `snprintf`.
`gps_mqtt_stateControl` does not use the LIS2DH12. `gps_mqtt_tracker`,
`lte_mqtt_tracker`, and `sleep_mode_sys_off` use its FIFO watermark over I2C as
a System OFF wake timer; its any-motion interrupt is used only in test firmware
such as `myprojects/experiments/accel_awake_test` and in the prototype
`myprojects/experiments/lte_still_tracker`.

## Language

Write all new or revised repository documentation and program text in English
only, including comments, docstrings, identifiers, log messages, and UI text.
Apply this rule to the content being changed; translating existing files is a
separate task. Conversation replies may use the user's preferred language.

## Experiments and decisions

When planning or recording a comparison of behavior, performance, power, or
design alternatives, read [`docs-obsidian/experiments/README.md`](docs-obsidian/experiments/README.md)
and use its template. Keep plans, reproducible evidence, and analysis in
`docs-obsidian/experiments/<NNNN>-<slug>/`. Record architectural decisions in `docs-obsidian/adr/`
with links to the supporting experiments. Keep implementation tickets in
`.scratch/` following the existing issue-tracker workflow.

Label planned, measured, simulated, and illustrative information explicitly.
Base measured conclusions on recorded runs and state the measurement scope,
units, variation, and limitations. A hypothetical percentage is not a result.

## Documents are a single source of truth

Write every fact, rule, decision, schema, number, or procedure in exactly one
place. Every other document that needs it links to that place. It does not copy,
restate, or summarize it in a way that could drift. Owners by kind:

- Decisions and their reasons: one ADR in `docs-obsidian/adr/`, listed in
  [`docs-obsidian/adr/README.md`](docs-obsidian/adr/README.md). A later ADR
  supersedes an earlier one explicitly; it does not silently restate it.
- Measured numbers: the experiment run that measured them, under
  `docs-obsidian/experiments/<NNNN>-<slug>/`, listed in
  [`docs-obsidian/experiments/README.md`](docs-obsidian/experiments/README.md).
  Elsewhere, link to the run instead of repeating the number.
- Contracts and schemas (MQTT payload, broker, HTTP APIs): `docs-obsidian/api-contract/`.
- Hardware specs, wiring, power design, and mass budget: one note per subject
  in `docs-obsidian/hardware/`.
- Each firmware or host application: one note in `docs-obsidian/firmware-and-software/`.
  A README inside `myprojects/<app>/` or `myprojects/experiments/<app>/` covers only build, run, and test, and links
  to that note.
- Dependencies, initialization order, Kconfig ownership, and build rules:
  [`docs-obsidian/AI_CODING_GUIDE.md`](docs-obsidian/AI_CODING_GUIDE.md).
- Domain terms: [`CONTEXT.md`](CONTEXT.md).
- Implementation tickets: `.scratch/<feature-slug>/`.
- Agent rules: this file; `docs-obsidian/agents/` for the conventions of one skill.
- The root [`README.md`](README.md) and the hub [`docs-obsidian/README.md`](docs-obsidian/README.md)
  hold the overview and navigation only, as links.

### Where documents live

- `docs-obsidian/` is the only documentation folder (an Obsidian vault). Do not
  add a `docs/` folder elsewhere.
- Inside the vault, link with Obsidian wikilinks (`[[hardware/README|Hardware Spec]]`)
  as the existing notes do, or with relative Markdown links. Files outside the
  vault use relative Markdown links, because GitHub does not render wikilinks.
- Number ADRs and experiments with four digits and add each new one to its index
  in the same commit.
- Keep the YAML front matter of a note that has it, and set its `updated:` to the
  date of the edit.

### Check on every edit of a document

Do this before committing, and say in your report that you did:

1. Search the repo for other places that state the same fact (`git grep` on the
   key terms, numbers, and file names). Keep the owner, and replace each copy
   with a link or delete it.
2. If you changed a fact, update or remove every place that linked to or depended
   on the old wording.
3. If no owner exists yet, create it in the right place above, then link to it.
4. Run `python3 .github/scripts/docs-check.py`. It checks Markdown links and
   anchors, wikilinks and their headings, the file cards of `.canvas` boards,
   the English-only rule, and the ADR and experiment indexes. It runs in CI and,
   where installed, in pre-commit.
5. Check the content against the system. `docs-check.py` does not, and its
   0 problems say nothing about whether a document is true. Compare what the
   document states as the present (paths, Kconfig options and defaults, pins,
   commands, numbers, and states such as "implemented" or "proposed") with the
   code, `prj.conf`, the devicetree, and the recorded runs. Report what you
   compared it with and what you could not check, such as hardware behavior.

After every change to the system (code, Kconfig, overlays, hardware, removal),
in the same piece of work, find the documents that describe what changed and
correct them. A change is not done while a document still states the old state
as the present.

## Agent skills

### Issue tracker

Issues and specs live as markdown files under `.scratch/<feature-slug>/`. See
`docs-obsidian/agents/issue-tracker.md`.

### Triage labels

The five canonical triage roles, each label string equal to its name. See
`docs-obsidian/agents/triage-labels.md`.

### Domain docs

Single-context: `CONTEXT.md` and `docs-obsidian/adr/` at the repo root. See
`docs-obsidian/agents/domain.md`.
