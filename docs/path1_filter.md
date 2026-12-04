# Path1-Filter: Konzept

Gilt für den Fork auf Basis `repeater-v1.19.0`. Code: `src/helpers/pathfilter/PathFilter.h` (Regel, Datei, Befehl, plattformfrei), `PathFilterNode.h/.cpp` (Datei und Anbindung), Einbindung in `examples/simple_repeater/MyMesh.cpp` (`allowPacketForward`). Host-Tests: `test/test_path_filter/` (Regel, Befehl, Datei) und `test/test_path_filter_mesh/` (echte `Mesh::onRecvPacket`: verarbeiten ja, weiterleiten nein). Die Befehle stehen in [cli_commands.md](cli_commands.md).

## Kurzfassung

Ein Schalter. Ist er an, leitet der Repeater kein Flood-Paket weiter, dessen Pfad-Hashes 1 Byte lang sind, unabhängig von der Hop-Zahl. Er verarbeitet das Paket aber selbst wie bisher (Anmeldung, Advert, Pfad-Antwort, ACK) und markiert es als gesehen. Nur der Hop-Filter verwirft ein Paket ganz. Ab Werk ist der Schalter aus. Befehl: `filter path1 on|off`, Zustand mit `filter path1` und am Ende von `get filter`.

## 1. Ist-Zustand im Code

- Die Hash-Größe legt der Absender fest: `getPathHashSize() = (path_len >> 6) + 1`, `getPathHashCount() = path_len & 63` (`src/Packet.h`). Größe 1 heißt Bits 6 bis 7 von `path_len` gleich 0.
- Jeder Repeater hängt beim Weiterleiten seinen Hash in der Größe des Pakets an den Pfad (`Mesh::routeRecvPacket`). Die Größe bleibt also auf dem ganzen Weg die des Absenders.
- `filterRecvFloodPacket` läuft vor `wasSeen`. Ein dort verworfenes Paket (Hop-Filter) wird nicht verarbeitet und nicht als gesehen markiert. Der Path1-Filter sitzt deshalb nicht dort: Er würde auch die lokale Verarbeitung sperren, zum Beispiel eine Flood-Anmeldung eines 1-Byte-Clients am Repeater selbst.
- `Mesh::allowPacketForward` wird für Flood-Pakete nur aus `Mesh::routeRecvPacket` gefragt, und dort erst nach der lokalen Verarbeitung (Advert, ACK, Peer-Daten, Gruppendaten). Das Ergebnis `false` heißt nur: nicht weiterleiten, das Paket ist da schon verarbeitet und als gesehen markiert.
- `allowPacketForward` wird auch für Direct-Pakete gefragt (Trace, Weiterleitung nach dem ersten Pfad-Eintrag). Der Filter prüft darum selbst auf Flood (`isRouteFlood`). Ein Zero-Hop-Paket (`advert.zerohop`) ist `ROUTE_TYPE_DIRECT` mit `path_len = 0` und läse sich als „Größe 1, 0 Einträge“: Eine Prüfung allein auf die Größe träfe es.

## 2. Regel

Nicht weitergeleitet wird, wenn alle Punkte zutreffen:

1. Hauptschalter an (`set filter on|off`), eigener Schalter an, Datei unbeschädigt.
2. Flood-Paket (`isRouteFlood`, also auch `TRANSPORT_FLOOD`).
3. `getPathHashSize() == 1`, bei jeder Hop-Zahl, auch 0.

Es wird nur `path_len` gelesen, nie der Pfad selbst. Direkte Pakete und Pakete mit Hash-Größe 2 oder 3 gehen durch. Der Filter wirkt nur auf die Weiterleitung fremder Fluten. Was dieser Repeater selbst sendet, prüft er nicht. Antworten auf Flood-Anfragen gehen in der Hash-Größe der Anfrage hinaus: Die Antwort auf eine 1-Byte-Anfrage ist wieder eine 1-Byte-Flut, die Nachbarn mit Filter nicht weitertragen.

## 3. Folgen

Weil die Absender meist mit 1 Byte senden und der Filter auch 0 Hops trifft, gilt bei eingeschaltetem Filter:

- Der Repeater trägt Fluten von Absendern mit 1-Byte-Hashes nicht mehr weiter, auch nicht die direkt vom Nachbarn. Sein Einzugsgebiet endet damit für solche Pakete an ihm.
- Er verarbeitet sie weiter: Adverts anderer Knoten lernt er, Flood-Anmeldungen und Anfragen an ihn werden beantwortet, Pfad-Antworten und ACKs kommen an.
- Weil er das Paket als gesehen markiert, trägt er es auch dann nicht weiter, wenn dieselbe Nachricht noch einmal ankommt. Kopien derselben Nachricht haben dieselbe Hash-Größe.
- Zero-Hop-Adverts und direkte Pakete bleiben unberührt.
- Der Filter trifft alle Absender mit 1-Byte-Hashes gleich. Einzelne Quellen sperrt der Hop-Filter, und der verwirft ganz.

## 4. Reihenfolge zu den anderen Filtern

| Stelle | Filter | Wirkung |
|---|---|---|
| `filterRecvFloodPacket` | Hop-Filter | Paket wird nicht verarbeitet, nicht weitergeleitet, nicht als gesehen markiert |
| `allowPacketForward`, vorletzte Prüfung | Kanalfilter | Paket wird verarbeitet, aber nicht weitergeleitet |
| `allowPacketForward`, letzte Prüfung | Path1-Filter | Paket wird verarbeitet, aber nicht weitergeleitet |

Der Path1-Filter fragt zuletzt, nach `flood.max`, Region, Schleifenerkennung und Kanalfilter. Sein Zähler zählt darum nur Pakete, die der Repeater sonst weitergeleitet hätte.

## 5. Schalter und Befehle

Der Path1-Filter hat einen eigenen Schalter und hängt zusätzlich am Hauptschalter `set filter on|off`. Sein Schalter folgt dem Hauptschalter nicht: `set filter on` schaltet ihn nie ein. Der Zustand des Hauptschalters wird bei jedem Paket vom Kanalfilter gelesen, es gibt keine zweite Kopie.

| Befehl | Antwort |
|---|---|
| `filter path1` | `path1 filter off, 0 not forwarded`. Bei aktivem Schalter und ausgeschaltetem Hauptschalter: `path1 filter on (main switch off, not active), 0 not forwarded` |
| `filter path1 on` | `OK path1 filter on`. Ist der Hauptschalter aus, hängt `, but the main switch is off (set filter on)` an |
| `filter path1 off` | `OK path1 filter off` |
| `get filter` | Antwort von Kanalfilter und Hop-Filter, dahinter `; path1 on` oder `; path1 off` (`; path1 off, file damaged` bei beschädigter Datei) |

Zähler: nicht weitergeleitete Pakete seit dem Start (32 Bit, hört bei Überlauf auf zu zählen), nur in `filter path1` sichtbar, `clear stats` setzt ihn zurück. Er geht nicht in die Datei. Jede andere Eingabe nach `filter path1` ergibt `Err - filter path1 [on|off]`. Der Knoten fragt den Path1-Filter vor dem Kanalfilter, weil dieser jedes `filter ...` annimmt und mit seiner Hilfe beantwortet.

## 6. Speicherung

Eigene Datei `/pathfilter`, Format `PSF1`, Version 1, genau 12 Byte: Magic (4), Version (1), Schalter (1), Reserve (2, 0), CRC-32 über die ersten 8 Byte (4, klein-endian). Die anderen Dateien bleiben unverändert.

Fehlt die Datei, ist der Filter aus. Beschädigt (Filter aus, Repeater startet, Datei bleibt): andere Länge als 12, falsches Magic, andere Version, falscher CRC, Schalter größer 1, Reserve nicht 0. `filter path1` nennt die Art des Fehlers, `filter path1 off` lehnt ab, `filter path1 on` ersetzt die Datei.

Geschrieben wird auf nRF52 und STM32 atomar über `/pathfilter.tmp` (Schreiben, Größe prüfen, umbenennen), auf ESP32 und RP2040 direkt, wie `/prefs.json`. Ein Schreibfehler meldet `Err - not saved (flash write failed), the change holds until reboot`.

## 7. Kosten

Ein Vergleich je Flood-Paket, kein Zugriff auf den Pfad, keine Entschlüsselung. RAM: ein Objekt mit Schalter, Fehlerkennung und 32-Bit-Zähler. Die Größen je Umgebung stehen in der README.

## 8. Offene Punkte und Prüfung

- Am Gerät nicht getestet: weder die Einbindung in `MyMesh.cpp` noch die Dateiablage im Flash.
- Es gibt keine Ausnahme für einzelne Absender oder Zero-Hop-Floods. Gewollt ist die pauschale Regel.
- Die zwei Zeilen in `MyMesh.cpp`, die den Filter fragen, sind im Host-Test von Hand nachgebaut, `MyMesh` selbst baut nicht auf dem Host. Die Regel und `Mesh::onRecvPacket` sind echter Code im Test.
- Host-Tests `pio test -e native` und `pio test -e native_asan`. `test_path_filter`: Größe 1, 2, 3 mit 0 bis 63 Hops, alle 256 Werte von `path_len`, alle 16 Payload-Typen, Flood, Transport-Flood, direkt (auch `path_len` 0), Schalter an und aus, Hauptschalter aus, Zähler, Befehlsparser, Datei (Layout, Rundreise, jede Fehlerart, jedes gekippte Bit, Heap-Puffer in genauer Größe), Zusammenspiel mit dem echten Kanalfilter. `test_path_filter_mesh`: Advert und Flood-ACK mit 1-Byte-Hashes werden verarbeitet und als gesehen markiert, aber nicht weitergeleitet; aus, Hauptschalter aus, Größe 2 und 3 werden weitergeleitet; Direct-Pakete nie betroffen; der Hop-Filter verwirft weiter ganz; Gegenprobe: derselbe Filter in `filterRecvFloodPacket` verliert das Advert, der Test sieht es.
