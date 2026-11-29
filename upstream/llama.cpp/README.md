# llama.cpp b12843, unverändert

Die Quelle, aus der `tools/llama` llama.cpp für QRX OS One 64 baut, so wie sie veröffentlicht wurde.

| Datei | |
| --- | --- |
| `llama.cpp-b12843.tar.xz` | `git archive --prefix=llama.cpp-b12843/` des Release-Tags `b12843` von https://github.com/ggml-org/llama.cpp (Commit `918fe468dbaae80bcdaf975c1b368023f2578ead`, 28.11.2026), ohne Änderungen |
| `SHA256SUMS` | Prüfsumme; `tools/llama/fetch.sh` prüft das Archiv dagegen, bevor es auspackt |

GitHubs eigenes Tag-Archiv war aus der Bauumgebung nicht abrufbar; das Archiv ist deshalb mit `git archive` aus einem
Klon des Tags erzeugt. Nachprüfen:

```sh
git clone --depth 1 --branch b12843 https://github.com/ggml-org/llama.cpp
git -C llama.cpp archive --prefix=llama.cpp-b12843/ --format=tar HEAD | xz -9 | sha256sum   # Inhalt, nicht Bytes:
tar xJf llama.cpp-b12843.tar.xz && diff -r llama.cpp-b12843 llama.cpp --exclude=.git
```

Lizenz: MIT (`LICENSE` im Archiv), mit den Lizenzen der mitgelieferten Teile unter `licenses/`. Die Änderungen für
QRX OS One 64 liegen getrennt davon in `tools/llama/patches/`.
