# Native TeX oracle

`tex_native_oracle.json` was captured on 2026-11-25 from the native TeX and
LaTeX input provider, before its retirement, using
`utils/capture_latex_native_oracle.ls`. Each case stores the source, input mode
and JSON-formatted native result. The Script facade test reads these snapshots
without invoking the native provider. This small initial sample does not qualify
the full engine or replace the existing native comparison corpus (S1.8,
D10.2.2).

The 2026-12-02 kernel-message, nested-heading, comma-list, source-mapping,
CSV, warning and informational messages, character-paragraph,
redirected-declaration and power-domain fixtures were captured from native input
revision `b350c38d` in an isolated build. The host's pre-handoff
in-memory parse route was restored for that build; the TeX engine itself was
unchanged. The wide-range additions to `tex_expl3_power_native.json` use the
same reference (S1.8, S4.6.2, D10.2.2v2).
