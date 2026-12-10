# Gerätetest: Port der FUOTA-Fixes und RXPS (Branch `t3/port-fuota-fixes-rxps-2`)

Stand: 10.12.2026. Getestet ist der Head `1b7bcbbc` (Basis `main` `2cdd4fe1`). Marcel hat den Gerätetest freigegeben (10.12.2026).
Rohdaten, Images und Skripte: `~/session-backups/meshcore-filter-geraetetest/` (`logs/`, `img/`, `tools/`, `STAND.md`).

## Aufbau

| Rolle | Gerät | Port (per esptool-MAC geprüft) | Image |
|---|---|---|---|
| Prüfling nRF52 | RAK4631 `rak4631-6808` | `/dev/cu.usbmodem20233301` | `RAK_4631_repeater-v1.19.0-filter2-test-1b7bcbbc` (zip, `ver` am Gerät belegt) |
| Prüfling ESP32 | Heltec V3 `heltecv3-ove10` (MAC 30:ed:a0:cb:4c:7c) | `/dev/cu.usbserial-0001` | `Heltec_v3_repeater-v1.19.0-filter2-test-1b7bcbbc` (`ver` am Gerät belegt) |
| Sender und Beobachter | Heltec V3 `heltecv3-jork` (MAC 48:ca:43:59:74:38) | `/dev/cu.usbserial-11` | Stock Companion USB v1.19.0 (`a292187`), Python `meshcore` 2.3.19 |

Funk für alle: 869,618 MHz, BW 62,5, SF7, CR5. Companion-TX 14 dBm (bei 1 dBm hörte der ove10 den Companion nicht), Prüflinge TX 3 bis 4 dBm.
Gebaut mit `FIRMWARE_VERSION=v1.19.0-filter2-test bash build.sh build-firmware <env>` aus `1b7bcbbc`, SHA-256 in `img/branch-sha256.txt`.
Ausgangswerte der Prüflinge wurden vor dem Flashen gesichert, siehe Rückbau am Ende.

## Ergebnisübersicht

Die Abschnitte "Punkt 1 bis 7" unten folgen den Prioritäten des Testauftrags. Die Tabelle ordnet sie dem Gerätetestplan aus `docs/port-fuota-fixes-rxps-ergebnis.md` Abschnitt 8 (Plan 1 bis 14) zu.

| Plan | Inhalt | Ergebnis | Beleg |
|---|---|---|---|
| 1 | Strom messen | nicht geprüft (NICHT GEMESSEN, kein lesbares Messgerät am Brett) | |
| 2 | Paketverlust `balanced` und `max` gegen `off` | teilweise: `balanced` gemessen, `max` nicht | Punkt 6 |
| 3 | F6, USB offen ohne Leser (nRF52) | teilweise: Branch hängt nicht, Wirkung des Fixes NICHT VERIFIZIERT | Punkt 4 |
| 4 | F3, `millis()`-Überlauf nach 48,5 Tagen | nicht geprüft (Laufzeit) | |
| 5 | Strom kappen während `savePrefs` | nicht geprüft | |
| 6 | F7, Advert mit Nullschlüssel (CC310) | nicht geprüft (kein Sender dafür am Brett) | |
| 7 | `agc.reset.interval` ungleich 0, 24 h | teilweise: 60 s Intervall, 1 h Dauerlauf je Gerät ohne Fehler, 24 h nicht | Punkt 6 |
| 8 | Register 0x8B5 nach Duty-Cycle-Schlaf | bestanden (RAK und Heltec V3, Diagnose-Build, mit Negativkontrolle am RAK) | Punkt 5 |
| 9 | Update von Stock 1.19 und von `filter1` | teilweise: `filter1` auf RAK und Heltec V3 bestanden, Stock 1.19 nicht geprüft | Punkt 1 |
| 10 | ESP32-Gegenprobe Heltec V3, RXPS an und aus | bestanden | Punkt 6 |
| 11 | F2 auf Nicht-Heltec-Board, 24 h Empfangsvergleich gegen Stock | nicht geprüft (nur Register und 1 h Dauerlauf) | |
| 12 | S1, Umschalten `balanced`/`off` unter Verkehr | bestanden | Punkt 12 |
| 13 | K1-Skript gegen den Repeater | bestanden (seriell und Fernadmin, RAK und Heltec V3) | Punkt 3 |
| 14 | RXPS-Datei von Hand kaputt | bestanden (Heltec V3) | Punkt 14 |

Bilanz: **5 bestanden** (8, 10, 12, 13, 14), **0 gescheitert**, **9 offen** (davon 4 teilweise geprüft: 2, 3, 7, 9; 5 nicht geprüft: 1, 4, 5, 6, 11). Codeänderung am Branch: keine, kein Fehlerfund.

## Punkt 1: Update von `repeater-v1.19.0-filter1` auf den Branch und zurück

**RAK4631, Ergebnis: bestanden.** Weg: serieller DFU (`adafruit-nrfutil dfu serial --singlebank --touch 1200`), kein Doppelreset nötig.
Ablauf: `filter1` (`v1.19.0-filter1-b49d1410`, Release-Zip) geflasht, Werte gesetzt (`set name gt_rak`, `set radio 869.618,62.5,7,5`, `set tx 3`, `set flood.max 33`, `set af 1.25`, `set advert.interval 77`, `set flood.advert.interval 5`, `set agc.reset.interval 60`, `set rxdelay 2.5`, `filter channel add #gtest hops 2`), Reboot, Schnappschuss 1 (`logs/rak-snap1-filter1.txt`).
Dann Branch-Image geflasht, Schnappschuss 2. `diff` Schnappschuss 1 gegen 2:

```
2c2   < -> v1.19.0-filter1-b49d1410 (Build: 04-Dec-2026)   > -> v1.19.0-filter2-test-1b7bcbbc (Build: 10-Dec-2026)
19c19 < -> ??: radio.rxps                                    > -> > desired=off,effective=continuous,supported=yes,err=0,fail=0,level=6,catch=10.2,preamble=16,rx=25313,sleep=11882
```

Alle anderen Zeilen gleich: Name, Funk, tx, repeat, flood.max, flood.max.type, agc.reset.interval, af, advert.interval, flood.advert.interval, multi.acks, int.thresh, rxdelay, txdelay, lat, lon, `get filter`, die ganze Kanalfilterliste mit `#gtest`. RXPS ist aus (`desired=off`).
Rückweg: im Branch `set radio.rxps balanced` und `off` (speichert die `rxps_*`-Schlüssel), danach `filter1` geflasht: Schnappschuss 3 gegen 1 **`diff` ohne Ausgabe, Exit 0** (`logs/rak-snap3-zurueck-filter1.txt`). Filter1 ignoriert die neuen Schlüssel und behält alle Werte, ohne Löschen.

**Heltec V3 (ove10), Ergebnis: bestanden.** Weg: `esptool write-flash 0x0 <merged>` für `filter1` (Dateisystem blieb, die alten Prefs `OV E10 - old` wurden gelesen), Werte gesetzt (`gt_v3`, tx 4, flood.max 34, af 1.5, advert 78, flood.advert 6, agc 60, rxdelay 3.5, `#gtest hops 2`), Schnappschuss 1; dann nur die App (`write-flash 0x10000`) auf den Branch, Schnappschuss 2: `diff` zeigt nur dieselben zwei Zeilen (`ver`, `get radio.rxps` jetzt `desired=off`). Rückweg auf `filter1` (App allein) nach `set radio.rxps balanced`/`off`: Schnappschuss 3 gegen 1 **`diff` Exit 0**.
Dateien: `logs/v3-snap1-filter1.txt`, `v3-snap2-branch.txt`, `v3-snap3-zurueck-filter1.txt`.

**Stock 1.19 als Rückweg: NICHT GEPRÜFT** (nur `filter1` als Rückweg gemessen; die Datei ist beim Zurückgehen in beiden Fällen gelesen worden).

## Punkt 2: Weiterleiten über Luft, Kanalfilter (RXPS aus)

**Ergebnis: bestanden.** Companion sendet auf `#fltest2` (Kanalhash 81, gleich wie `#wardriving`, aber anderer MAC) und `#fltest1` (Filtereintrag `drop`, Hash 32), beide Prüflinge `repeat on`.
Der Beobachter sieht je gesendeter `#fltest2`-Nachricht beide Weiterleitungen (Pfad d8 = RAK, Pfad e0 = ove10), zum Beispiel:

```
SEND idx 2 gt-P1
[0.51s] RX FLOOD GRPTXT hs=1 hops=1 path=d8 ch=81 ...
[1.09s] RX FLOOD GRPTXT hs=1 hops=1 path=e0 ch=81 ...
```
(drei von drei gesendeten Nachrichten, beide Pfade; `logs/p2-fwd-test.txt`). Für zwei gesendete `#fltest1`-Nachrichten (`gt-Q1-drop`, `gt-Q2-drop`) kam keine Weiterleitung, und die Zähler beider Prüflinge zeigen `8 #fltest1 32 drop 2/2` (RAK und ove10, `filter channel list`).
Falle am Brett: der ove10 trug noch Regionen aus seiner früheren Rolle (`region list denied` = `*`), ungescopte Floods wurden darum verworfen; für den Test `region allowf *` gesetzt (Rückbau über den Flash-Abzug).

## Punkt 3: K1-CLI-Stichproben

**Ergebnis: bestanden, seriell und über LoRa-Fernadmin, auf RAK und Heltec.** Fernadmin: Companion loggt per LoRa ein (`LOGIN_SUCCESS`, `is_admin: True`) und schickt die Befehle als CLI-Text; `logs/rak-k1-serial.txt`, `rak-k1-remote.txt`, `v3-k1-serial.txt`, `v3-k1-remote.txt`.

| Befehl | Antwort (alle vier Läufe gleich) |
|---|---|
| `set tx 20.0` / `get tx` | `OK` / `> 20` |
| `set tx 20.5`, `set tx 31`, `set tx -10`, `set tx abc` | `Error, tx -9..30` |
| `set repeat ON` / `OFF` / `on` / `off` | `OK - repeat is now ON/OFF`, `get repeat` folgt (`on`/`off`) |
| `set repeat maybe` | `Error, on or off` |
| `set agc.reset.interval 5000` / `get ...` | `OK - interval rounded to 1020` / `> 1020` |
| `set agc.reset.interval -5` | `Error, must be 0-1020` |
| `powersaving status` | `off` |
| `powersaving ON`, `powersaving onx` | `Error, on, off or status` |
| `set flood.max 64` / `65` / `abc` | `OK` / `Error, must be 0-64` / `Error, must be 0-64` |
| `set multi.acks 2` | `Error, must be 0-1` |
| `set cad ON` | `Error, on or off` |
| `set lat 53,5` / `5.35e1` | `Error, lat -90..90, decimal point` / `OK`, `get lat` = `53.5` |

Auf der Fernstrecke wurden dieselben Fälle geprüft (ohne `lat` und `multi.acks`, die nur seriell). Alle Antworten stimmen mit der Tabelle in `docs/port-fuota-fixes-rxps-ergebnis.md` Abschnitt 0 überein.

## Punkt 4: F6 USB-Wächter auf nRF52

**Ergebnis: Branch bestanden, Wirkung des Fixes NICHT VERIFIZIERT (die Kontrolle mit `filter1` stallt am RAK nie).**
Branch am RAK: Port offen mit DTR, 60 s lang jede Sekunde `stats-radio`, nie gelesen. Uptime vorher/nachher `1445` → `1521` s (also kein Neustart, +76 s in 76 s Wanduhr), und der Companion sah in der Zeit alle drei gesendeten Floods weitergeleitet (Pfad d8, `logs/f6-branch-*.txt`).
Kontrolle mit `filter1` (ohne F6), drei Varianten: `stats-radio` 1 Hz x 60 s; `filter channel list` mit 10 Hz x 60 s (11.300 B hinein, ca. 100 KB Antworten); 150 x `ver` als Burst und 45 s halten. Keine Variante stallte: Uptime lief weiter (11→84 s, 98→168 s, 184→295 s), Weiterleitungen kamen, kein Neustart (`logs/f6-filter1-*.txt`, `f6b-*`, `f6c-*`). Auf diesem Rechner (macOS) leert der Host-Treiber die Bulk-In-Puffer offenbar auch ohne Leser; der Stau aus dem KB (T114, 14.11.) ließ sich am RAK nicht auslösen. Damit ist nur belegt, dass der Branch bei unlesendem Port nicht hängt, nicht dass F6 das behebt.

## Punkt 5: F2, Register 0x8B5 nach Warm-Sleep und Reboot (SX1262)

**Ergebnis: bestanden auf RAK4631 und Heltec V3, mit Negativkontrolle.** Es gibt keinen CLI-Befehl im Branch; gemessen mit einem **lokalen Diagnose-Patch** auf `1b7bcbbc` (nicht committet, `logs/diag-agcbit.patch`, Images `img/diag/`, Version `v1.19.0-filter2-diag-1b7bcbbc`): `get radio.agcbit` liest 0x8B5, 0x8AC und die Retention-Liste ab 0x029F; `get radio.agcsleep` schickt den Chip in Warm-Sleep, weckt ihn per Standby und liest erneut. Danach sind wieder die reinen Branch-Images geflasht (Punkte 1, 2, 6 und folgende mit Branch-Image).

RAK4631, Warm-Sleep (`logs/p5-rak-c1.txt`):
```
agcbit   8b5=05 e=0 8ac=96 ret=02,08ac,08b5 busy0=0 rxps_armed=0
agcsleep pre=05 sleep_err=0 after=05 e=0 8ac=96 ret=02,08ac,08b5   (dreimal)
```
Negativkontrolle, gleiche Messung mit `-D DIAG_NO_RETAIN` (Retention-Liste nur 0x08AC, also ohne den Teil 2 von F2; `logs/p5-rak-negativkontrolle.txt`):
```
agcbit   8b5=05 ... ret=01,08ac,fd1a
agcsleep pre=05 ... after=04 ... ret=01,08ac,fd1a   (Bit 0 weg nach dem ersten Warm-Sleep, bleibt weg)
```
Das Messverfahren sieht den Verlust also, und der Branch verhindert ihn.
RXPS an (`balanced`, `agc.reset.interval 60`): 5 Minuten alle 17 s lesen, danach Reboot mit gespeichertem RXPS (8 Lesungen) und RXPS aus (3 Lesungen): **31 Lesungen am RAK, alle `8b5=05`, keine abweichende**, `get radio.rxps` `effective=armed,err=0,fail=0` (`logs/p5-rak-rxps.txt`); 5 Lesungen fielen in die Schlafphase des Chips (`busy0=1`) und lasen trotzdem 05.
Heltec V3 (ove10): Warm-Sleep dreimal `after=05`, `ret=02,08ac,08b5` (`logs/p5-v3-c1.txt`); RXPS-Lauf gleich aufgebaut: **31 Lesungen alle 05**, 11 davon bei `busy0=1` (`logs/p5-v3-rxps.txt`). Negativkontrolle am Heltec nicht gemacht (der Codepfad ist derselbe wie am RAK).

## Punkt 6: RXPS `balanced` im Dauerlauf (RAK und Heltec V3, Branch-Image)

**Ergebnis: bestanden für Stabilität, Verlustvergleich nicht belastbar.** Jede Phase: der Companion sendet alle 15 s eine Nachricht auf `#fltest2`, der Beobachter zählt, wer sie weiterleitet (d8 = RAK, e0 = Heltec V3). `agc.reset.interval 60` auf beiden. Skript `tools/p6.sh`, Rohdaten `logs/p6.txt`, `p6-{A,B,C}.json`.

| Phase | RXPS | gesendet | RAK (d8) | Heltec V3 (e0) | beide |
|---|---|---|---|---|---|
| A | off | 40 | 40 | 40 | 40 |
| B | balanced, 32 min | 130 | 124 | 130 | 124 |
| C | off | 40 | 38 | 40 | 38 |

Zustand am Ende von Phase B (RXPS an, 2798 s RAK und 2697 s Heltec Laufzeit seit dem Reset der Zähler):
```
RAK  desired=on,effective=armed,supported=yes,err=0,fail=0,level=6,catch=10.2,preamble=16,rx=25313,sleep=11882,erx=25016,eslp=11882
     {"recv":494,"sent":171,"flood_tx":170,"recv_errors":2}  {"errors":0,"queue_len":0}
V3   desired=on,effective=armed,supported=yes,err=0,fail=0,...,erx=25016,eslp=11882
     {"recv":424,"sent":168,"flood_tx":168,"recv_errors":0}  {"errors":0,"queue_len":0}
```
Am Ende von Phase C: `desired=off,effective=continuous,err=0,fail=0`, `errors 0`, `queue_len 0` auf beiden. Kein Hänger, keine Neustarts (Uptime lief durchgehend).
Verlust: Heltec V3 leitete in allen drei Phasen jede Nachricht weiter (210 von 210). Der RAK ließ in Phase B sechs von 130 aus (4,6 %), in Phase C mit RXPS aus zwei von 40 (5 %), in Phase A keine von 40. Einseitiger Fisher-Test `balanced` gegen `off` (6 von 130 gegen 2 von 80): p = 0,35, also kein belegter Unterschied, aber mit dieser Stichprobe auch kein Beleg für Gleichheit. Der RAK hatte in Phase B zwei `recv_errors`, danach keine neuen. Dass beim RAK schon ohne RXPS Nachrichten fehlten, deutet auf Kollisionen mit dem gleichzeitig sendenden Heltec V3 oder verpasste Mitschnitte beim Beobachter hin (Vermutung, nicht untersucht). Der PoC-Wert 0,54 % Verlust ist damit weder bestätigt noch widerlegt. Plan 2 `max` wurde nicht gemessen. Hinweis zu den Zählern: Phase C wurde nicht zurückgesetzt, die C-Zähler laufen seit dem Start von Phase B.

## Punkt 7: Strom

**NICHT GEMESSEN.** Kein Messgerät am Brett lesbar (KB: kein Stromzähler am Brett). Die Wirkung von RXPS auf den Verbrauch ist hier nicht belegt. Nur die Registerprobe (`erx=25016`, `eslp=11882`) zeigt, dass der Duty-Cycle läuft (`effective=armed`).

## Punkt 12 (Plan): S1, Umschalten unter Verkehr

**Ergebnis: bestanden.** Der Companion sendet 60 Floods im Sekundentakt (`tools/soak.py`, Tag p12). Währenddessen schalten beide Prüflinge je 25 Mal im Abstand von 1,5 s zwischen `set radio.rxps balanced` und `set radio.rxps off` um (RAK mit `tools/toggle.py` über Serial, Heltec V3 über die Hold-Sitzung), also auch während Sende- und Empfangsphasen. Vor dem Lauf `clear stats`.
```
RAK  Umschaltungen 25, Zeilen mit Error: 0; danach: recv 57, sent 39, flood_tx 39, recv_errors 0, errors 0, queue_len 0
     desired=on,effective=armed,supported=yes,err=0,fail=0,...
V3   Umschaltungen 25 (FIFO); danach: recv 87, sent 56, flood_tx 56, recv_errors 0, errors 0, queue_len 0
     desired=on,effective=armed,supported=yes,err=0,fail=0,...
```
Der Beobachter sah 55 der 60 gesendeten Nachrichten, davon leitete der Heltec V3 alle 55 weiter und der RAK 24. Bei einer Nachricht pro Sekunde auf SF7 und 62,5 kHz ist der Kanal ausgelastet; warum der RAK weniger weiterleitet, wurde nicht untersucht (Vermutung, ungeprüft: Sendepause durch `af 1.25` und `rxdelay 2.5`). Keine Zähler `err`, `fail`, `recv_errors` oder `errors` stiegen, beide Geräte liefen nach den 25 Wechseln weiter und antworteten auf CLI. Dateien: `logs/p12.txt`, `p12-soak.txt`, `p12-rak-toggle.txt`, `p12.json`.

## Punkt 14 (Plan): RXPS-Datei von Hand kaputt

**Ergebnis: bestanden (Heltec V3, Branch-Image).** Die SPIFFS-Partition (0x670000, 0x180000) wurde ausgelesen, mit `mkspiffs -u` entpackt, in `prefs.json` `rxps_en:0` auf `1` und `rxps_level:6` auf `9` gesetzt, mit `mkspiffs -c -b 4096 -p 256 -s 1572864` neu gepackt und zurückgeschrieben (`Hash of data verified`). Nach dem Neustart:
```
ver                  -> v1.19.0-filter2-test-1b7bcbbc (Build: 10-Dec-2026)
get radio.rxps       -> > desired=off,effective=continuous,supported=yes,err=0,fail=0,level=6,catch=10.2,preamble=16,rx=25313,sleep=11882
get name             -> > gt_v3   (restliche Prefs unverändert gelesen)
```
Eine ungültige Stufe mit gesetztem Schalter schaltet RXPS also nicht ein, die Stufe fällt auf den Standard 6 zurück. Am RAK nicht wiederholt (dieselbe `sanitiseRxPowerSavingConfig`). Dateien: `logs/p14-fs-before.bin`, `p14-fs-after.bin`, `p14-ove10-boot.txt`.

## Nicht geprüft und Einschränkungen

* Plan 1 Strom, Plan 4 F3 (48,5 Tage), Plan 5 Strom kappen bei `savePrefs`, Plan 6 F7 Nullschlüssel, Plan 11 (24 h Empfangsvergleich gegen Stock), Plan 7 über 24 h, Plan 2 mit `max`.
* Rückweg auf Stock 1.19 nicht gemessen, nur auf `filter1`.
* F6: Wirkung auf nRF52 am RAK mit macOS nicht auslösbar (auch `filter1` stallt nicht), darum NICHT VERIFIZIERT. Ein A/B-Test am T114 (der Stau stammt von dort) wurde nicht gemacht.
* Punkt 5 (0x8B5) lief mit einem lokalen Diagnose-Patch auf `1b7bcbbc`, der nicht im Branch ist (`logs/diag-agcbit.patch`). Die Aussage gilt für denselben Code plus Lesebefehle. Heltec V3: keine Negativkontrolle.
* Der Beobachter (Companion mit `meshcore` 2.3.19) hat bei Floods im Sekundentakt Lücken, die Zählungen sind Untergrenzen der Weiterleitungen.
* Ove10 trug vorher Regeln `denyf *`; für Punkt 2 `region allowf *` gesetzt (nur im Test, durch den Flash-Abzug wieder entfernt).

## Rückbau und Zustand der Geräte

| Gerät | Vorher | Rückbau | Beleg nachher |
|---|---|---|---|
| RAK4631 `rak4631-6808` | `v1.19.0-filter2-2cdd4fe1`, Name `fuota_dev_1.18`, 869.4625244/62.5/7/5, tx 1, repeat on, flood.max 64, agc 0, af 1.0, advert 60, flood.advert 3, 5 Werkseinträge | serieller DFU `RAK_4631_repeater-v1.19.0-filter2-2cdd4fe1.zip` (SHA-256 `3974c01c…`), Werte gesetzt, Kanäle `#gtest` und `#fltest1` entfernt, Neustart | `logs/restore-rak-nach.txt`: alle Werte wie vorher, `get radio.rxps` = `??: radio.rxps`, Filterliste 1/1 mit den fünf Werkseinträgen |
| Heltec V3 `heltecv3-ove10` | MeshObserver 0.1.0 (Marcels Observer-Firmware) | `esptool write-flash 0x0 img/heltecv3-ove10-flash-before.bin` (8 MB, SHA-256 `6c02c14b…`) | `Hash of data verified`; Boot: `MeshObserver 0.1.0 boot 20 origin Observer-CBB8 ... radio ok` (`logs/restore-ove10.log`) |
| Heltec V3 `heltecv3-jork` | Repeater `v1.18.0-81dbae5`, Name `KiekR Test R1 NoPos`, tx 22 | `write-flash 0x0 img/heltecv3-jork-flash-before.bin` (SHA-256 `e4bce194…`) | `Hash of data verified`; `ver`, Name, `get radio` `869.6179809,62.5,8,8`, tx 22, repeat on, flood.max 64 wie vorher (`logs/restore-heltec-nach.txt`) |

**Abweichung RAK:** Das ursprüngliche Admin-Passwort des RAK ist unbekannt (nicht lesbar und vorher nicht gesichert), es steht noch auf dem Testwert. Marcel muss es setzen, wenn er das Gerät wieder fernadministriert; über die serielle Konsole geht `password <neu>`. Das Admin-Passwort von jork und ove10 ist durch den Flash-Abzug wieder das alte.
Übrige RAK-Werte, die ich im Test nicht angefasst habe (txdelay, int.thresh, lat, lon), blieben unverändert.

## Fallen am Brett

* `kb device claim` einzeln je Gerät, mehrere Geräte in einem Aufruf belegen nur das letzte.
* Port öffnen setzt einen ESP32 zurück (Zähler weg): Hold-Sitzung mit FIFO (`tools/hold.py`, `tools/v3.sh`).
* esptool liest bei 460800 und 921600 Baud Dateisystem-Abzüge fehlerhaft ("Invalid head of packet"), 230400 geht. Schreiben bei 460800 ging.
* Der Heltec V3 mit `serial-0001` hat in diesem Bestand SPIFFS, nicht LittleFS: `mkspiffs -u/-c` mit 4096/256, Prefs in `/prefs.json` sind keine strenge JSON (unquotierte Schlüssel).
* Companion-TX 1 dBm erreicht den ove10 nicht, 14 dBm schon.
