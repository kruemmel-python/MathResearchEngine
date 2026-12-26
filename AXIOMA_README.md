# MRE – AXIOMA

Lokale Multi-Agenten-Schicht für Math_re. LFM3-Omni erzeugt nur untrusted
Forschungsvorschläge; Math_re führt numerische Tests aus und Lean ist die
einzige Instanz, die einen Kandidaten als `FORMALLY_PROVEN` ausweisen darf.

## Start

```powershell
cd H:\MRE_AXIOMA
.\BUILD_WINDOWS.ps1 -Parallelism 2
.\RUN_AXIOMA_LITERT.ps1
.\RUN_AXIOMA_RESEARCH.ps1 -Topic 'Untersuche eine mathematische Hypothese.' -AgentCount 4
```

Die native Forschungsoberfläche startet und baut bei Bedarf gezielt mit:

```powershell
.\START_AXIOMA_IDE_WINDOWS.ps1
```

Sie bietet Themenfeld, 1/2/4-Agenten-Auswahl, lokales Token-Budget, Live-Log
und direkten Zugriff auf die Laufartefakte.

`-AgentCount` akzeptiert `1`, `2` oder `4`. Die Rollen sind in dieser Reihenfolge
`EXPLORATOR`, `ANALYTICUS`, `FALSIFICATOR`, `DEMONSTRATOR`. Sie verwenden eine
einzige lokale LiteRT-Modellinstanz mit getrennten, aufeinander aufbauenden
Kontexten; sie laden keine vier Modellkopien.

## Prüfbarkeit

Jeder Lauf erzeugt unter `axioma_runs\axioma_<Zeitstempel>`:

- `manifest.json`: Rollen, Laufzeit, Backend und Strukturstatus.
- `<ROLLE>.json`: normalisiertes, maschinenlesbares Forschungsartefakt.
- `<ROLLE>.raw.txt`: unveränderte Modellantwort, falls der bekannte LFM3-
  JSON-Hüllenfehler verlustfrei normalisiert wurde.
- `verification_report.json`: Ergebnisse der Math_re-Numerik und ggf. Lean.
- `axioma_memory.sqlite`: getrennt vom Math_re-Kandidatenspeicher, mit
  untrusted Laufartefakten und Metadaten.

Eine Antwort des Modells ist niemals ein Beweis. Insbesondere bedeuten
`NUMERIC_SURVIVED` und `NOT_NUMERIC` keinen formalen Beweis. Ausschließlich
`FORMALLY_PROVEN` im Verifikationsbericht ist Lean-verifiziert.
Nur DEMONSTRATOR darf einen Lean-Verifikationsauftrag stellen; Lean-Code aus
anderen Rollen wird als `ROLE_POLICY_REJECTED` dokumentiert.

Bei einer behaupteten Summe muss mindestens eine der numerischen Seiten selbst
eine `sum_{i=1}^n(...)`-Struktur enthalten. Andernfalls erhält das Artefakt
`NUMERIC_ENCODING_MISMATCH`; eine Modellantwort kann die Aussage also nicht
durch eine davon losgelöste Tautologie wie `x^2=x^2` ersetzen.

Der numerische Ausdrucksevaluator akzeptiert `x` und `y`; für häufige
eindimensionale Forschungsnotation wird `n` als Alias von `x` akzeptiert.
Zusätzlich wird die begrenzte natürliche Summenschreibweise
`sum_{i=1}^n(<Ausdruck>)` ausgewertet, einschließlich kompakter Produkte wie
`2i`. Integrations- und sonstige nicht unterstützte Spezialnotationen werden
nicht geschätzt, sondern transparent als `NOT_NUMERIC` protokolliert.

## Vergleich 1 / 2 / 4 Agenten

```powershell
.\RUN_AXIOMA_COMPARISON.ps1 -Topic 'Untersuche die Identität x+x=2*x.'
```

Der Runner speichert `comparison_report.json` auf H: mit Laufzeit,
abgeschlossenen/strukturierten Rollen, Verifikationsresultaten und Working Set
der gemeinsam verwendeten Modellinstanz.

## Lokale Speicherregel

Die Axioma-Skripte leiten temporäre Dateien, Caches, App-Daten und Python-
Bytecode nach `H:\MRE_AXIOMA\.runtime` um. Windows verwaltet die
Auslagerungsdatei systemweit; der aktuelle geprüfte Zustand ist pagefile-frei,
damit `C:\pagefile.sys` nicht angelegt wird. Ohne Pagefile muss der Build mit
begrenzter Parallelität erfolgen; deshalb ist `BUILD_WINDOWS.ps1` standardmäßig
auf zwei parallele Jobs und den Axioma-Kern begrenzt. Ein Vollbuild bleibt über
`-AllTargets` möglich, benötigt aber deutlich mehr Arbeitsspeicher.
