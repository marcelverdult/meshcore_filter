# Hop-Filter: Konzept

Gilt für den Fork auf Basis `repeater-v1.19.0`. Code: `src/helpers/hopfilter/HopFilter.h` (Regel, Datei, Befehle, plattformfrei), `HopFilterNode.h/.cpp` (Datei und Anbindung), Einbindung in `examples/simple_repeater/MyMesh.cpp` (`filterRecvFloodPacket`). Host-Tests: `test/test_hop_filter/`. Die Befehle stehen in [cli_commands.md](cli_commands.md).

## Kurzfassung

Ein Repeater hält bis zu 8 Regeln über andere Repeater (je 3 Byte Präfix des Public Keys). Trifft eine Regel einen Flood, wirft er ihn weg, bevor Mesh ihn ansieht: nicht verarbeitet, nicht weitergeleitet, nicht als gesehen markiert.

Eine Regel ist eine lückenlose Folge aus 1 oder 2 Präfixen (A, oder A dann B, A näher am Absender) und ein Anker, der sagt, wo im Pfad die Folge steht:

| Anker | 1 Präfix | 2 Präfixe |
|---|---|---|
| `end` (Standard) | der letzte Eintrag ist A | der vorletzte ist A und der letzte ist B |
| `start` | `path[0]` ist A | `path[0]` ist A und `path[1]` ist B |
| `path` | nicht erlaubt | A und B stehen direkt hintereinander, an beliebiger Stelle |

Ist der Pfad kürzer als die Folge, trifft die Regel nicht. Ein Pfad mit 0 Einträgen wird nie gefiltert. Verglichen werden je Eintrag nur die `getPathHashSize()` Byte (1, 2 oder 3), die das Paket trägt.

`end` mit einem Präfix ist die ursprüngliche Fassung des Filters: Er sperrt zum Beispiel eine Internet-Bridge bei ihren direkten Nachbarn.

## 1. Ist-Zustand im Code

- Der Pfad hat 1, 2 oder 3 Byte je Eintrag, die Größe legt der Absender fest: `getPathHashSize() = (path_len >> 6) + 1`, `getPathHashCount() = path_len & 63` (`src/Packet.h`).
- Jeder Repeater hängt beim Weiterleiten seinen eigenen Hash hinter den Pfad (`Mesh::routeRecvPacket`). Der letzte Eintrag ist damit der Repeater, von dem dieser Knoten das Paket gehört hat.
- `filterRecvFloodPacket` läuft vor `wasSeen`. Ein verworfenes Paket gilt deshalb nicht als gesehen: Kommt dieselbe Nachricht später über einen anderen Weg, nimmt der Knoten sie an.

## 2. Regel

Verworfen wird, wenn alle Punkte zutreffen: Schalter an, Datei unbeschädigt, Liste nicht leer, Flood-Paket (`isRouteFlood`), mindestens 1 Pfad-Eintrag, Hash-Größe höchstens 3, `Anzahl * Größe` höchstens `MAX_PATH_SIZE`, und eine Regel trifft. Die Regeln werden in Listenreihenfolge geprüft. Ein Paket zählt nur bei der ersten treffenden Regel, und zwar in dem Zähler seiner Hash-Größe (1, 2 oder 3 Byte). Direkt geroutete Pakete werden nicht gefiltert.

Bei einer Hash-Größe von 1 Byte trifft eine Regel auch fremde Repeater mit gleichem ersten Byte (1/256 je Nachbar). Darum warnt `filter hop add`, wenn ein bekannter Nachbar mit dem gleichen ersten Byte anfängt, für beide Präfixe einer Regel. Die Regel wird trotzdem gespeichert.

## 3. Fälschbarkeit

Den Pfad schützt keine Signatur. Wer sendet, schreibt jeden Hash hinein.

| Stelle | Wer schreibt sie | fälschbar |
|---|---|---|
| letzter Eintrag | der Repeater, der das Paket weitergibt, nach dem Empfang | nein, nur der Nachbar schreibt ihn |
| alle früheren Einträge | Absender oder frühere Repeater | ja: Ein Absender kann einen Pfad vorbelegen |

- `end` mit 1 Präfix ist fälschungssicher: Den letzten Eintrag setzt der Nachbar selbst.
- `end` mit 2 Präfixen: Der letzte Eintrag B ist sicher, der vorletzte A kann der Sender (oder eine Bridge, die Pakete einspeist) durch einen anderen Eintrag ersetzen.
- `start` und `path` sind umgehbar und vorbelegbar. Ein Treffer ist ein Hinweis, kein Beweis, dass das Paket über diese Repeater gelaufen ist. Wer ein Paket einspeist, kann auch die gesperrte Folge in sein eigenes Paket schreiben und es damit selbst sperren lassen. Pakete Dritter, die ehrlich durch das Mesh laufen, kann er so nicht sperren lassen.
- Gegen das Umgehen hilft nur `end` mit einem Präfix.

## 4. Speicherung

Eigene Datei `/hopfilter`, Format `HPF1`, Version 1. Kopf 8 Byte (Magic 4, Version 1, Anzahl 1, Schalter 1, Reserve 1), dann je Eintrag 8 Byte, am Ende CRC-32 (4 Byte klein-endian). Bei 8 Einträgen 76 Byte (`HPF_FILE_MAX`).

| Byte | Feld | Inhalt |
|---|---|---|
| 0 bis 2 | Präfix | erstes Präfix A |
| 3 | Modus | Bits 0 bis 1 Anker (0 `end`, 1 `start`, 2 `path`), Bit 2 zwei Präfixe |
| 4 bis 6 | Präfix2 | zweites Präfix B, bei einem Präfix 0 |
| 7 | Reserve | 0 |

Gültige Modus-Werte: 0 (`end`, 1 Präfix), 1 (`start`, 1), 4 (`end`, 2), 5 (`start`, 2), 6 (`path`, 2). Die Dateien der Fassung ohne Anker (Byte 3 bis 7 immer 0) laden unverändert als `end` mit 1 Präfix und werden beim Speichern byte-gleich zurückgeschrieben. Eine neuere Datei mit Ankern ist für eine ältere Fassung eine beschädigte Datei (Reserve nicht 0): Sie schaltet dort den Filter aus.

Beschädigt (Filter aus, Liste leer, Repeater startet, Datei bleibt): zu kurz oder zu lang, falsches Magic, andere Version, mehr als 8 Einträge, falscher CRC, Schalter größer 1, Kopf-Reserve nicht 0, Modus ungültig (auch `path` mit 1 Präfix), Reserve nicht 0, Präfix2 ungleich 0 bei einem Präfix, zwei Präfixe mit gleichem A und B, dieselbe Regel zweimal. `add` und `del` lehnen dann ab, `list` nennt die Art des Fehlers, `set filter on` ersetzt die Datei durch die leere Liste.

Geschrieben wird auf nRF52 und STM32 atomar über `/hopfilter.tmp` (Schreiben, Größe prüfen, umbenennen), auf ESP32 und RP2040 direkt, wie `/prefs.json`. Ein Schreibfehler meldet `Err - not saved (flash write failed), the change holds until reboot`.

## 5. Schalter

Der Schalter `set filter on|off` ist der gemeinsame Hauptschalter von Kanalfilter und Hop-Filter. Der Hop-Filter nimmt den Befehl vor dem Kanalfilter an, setzt seinen eigenen Schalter und speichert die Datei, der Kanalfilter prüft den Wert und antwortet. Ein ungültiger Wert ändert nichts.

## 6. Kosten

- Rechenzeit: je Flood-Paket höchstens 8 Regeln, `path` mit höchstens 62 Vergleichspaaren je Regel, ohne Entschlüsselung (berechnet, nicht gemessen).
- RAM: ein Eintrag 8 Byte, Zähler 8 mal 3 mal 4 Byte. Die Größen je Umgebung stehen in der README.

## 7. Prüfung

Host-Tests `pio test -e native -f test_hop_filter` und `pio test -e native_asan`: jede Regelart gegen 15 Pfade mit Hash-Größe 1, 2 und 3, Beispiele (Regel A,B: `X,A,B,Y` und `A,B` verworfen, `A,X,B` und `B,A` durch), kurze Pfade, alle 256 Werte von `path_len`, Parser (Ablehnungen, Duplikate, `del`), Seiten und Antwortlänge, Zufallseingaben, Kollisionswarnung für beide Präfixe, Datei (alte Datei, Layout, Rundreise, alle 256 Modus-Werte, jedes gekippte Bit). Am Gerät nicht getestet: die Einbindung in `MyMesh.cpp` und die Dateiablage im Flash der neuen Fassung.
