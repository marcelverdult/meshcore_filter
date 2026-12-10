# Port der FUOTA-unabhängigen Fixes und von RXPS in den Filter-Fork: Ergebnis

Branch `t3/port-fuota-fixes-rxps-2`, Basis `main` `2cdd4fe1` (Filter-Fork auf Stock `repeater-v1.19.0`). Der erste Port lag auf `e2334fc6`
(Branch `t3/port-fuota-fixes-rxps`, Head `c8e0a489`, bleibt stehen); dieser Branch ist darauf rebased, siehe Abschnitt 0.
Die Abschnitte 1 bis 5 beschreiben den ersten Port, 6 bis 9 sind auf den Stand dieses Branches gebracht.
Quelle: PoC `meshcore-fuota-poc`, `origin/main` `91c425ca`. Alle Commits sind signiert, nichts ist gepusht oder gemergt,
kein Gerät wurde geflasht. **Nichts davon ist auf einem Gerät geprüft.** Geprüft sind Host-Tests und Builds.

Entscheidung (Marcel, 10.12.2026): Fixes und RXPS ab Werk aus. S2 (Leerlauf-Gate) und alle FUOTA-Teile bleiben weg.

## 0. Rebase und Review-Fixes

Review: `docs/review-port-fuota-fixes-rxps.md` (B1, S1, S2, K1 bis K3, H1 bis H5). Rebase auf `main` `2cdd4fe1`, alle Commits signiert,
keine Claude-Attribution, nichts gepusht, kein Gerät geflasht. **Nichts davon ist auf einem Gerät geprüft.**

### Commits alt zu neu

| Alt (Kette bis `c8e0a489`) | Neu | Bemerkung |
|---|---|---|
| `172e490b` F1 | `4c54319d` | unverändert |
| `60bcffa4` F5 | `c52ef734` | auto-gemergt mit `0d376f49` (begrenzte Argument-Kopien) |
| `0c1c84b6` F6 | `d635d5d5` | unverändert |
| `98e3a07f` F3 | `2b888b67` | unverändert |
| `5c7d0d1c` F4 | **verworfen** | `main` hat `0d15f901` (`AtomicFile`: Temp-Datei, Größenprüfung, `rename`, Rückfall bei vollem Flash). Von F4 bleibt nichts übrig (Suche nach `PrefsFile`, `prefsSaveAtomic`, `prefsDropStale`, `test_prefs_atomic`: nur noch Erwähnungen in diesem Bericht). Kein anderer Commit hing davon ab |
| `5b564adc` F7 | `b7e4faf4` | Commit-Text ohne den PoC-Branchnamen (K2), nur der PoC-Commit `4af2aab3` als Quelle |
| `c5ba07fd` F2 Teil 1 | `76f9c8be` | unverändert |
| `2bfc0a89` RXPS | `aff19f2b` | Konflikt in `CommonCLI.h` gelöst: `extra_sf` (`b6e3222a`) und die `rxps_*`-Keys stehen beide im `RadioPrefs`. `loadPrefs`/`savePrefs` in `CommonCLI.cpp` blieben die von `main` |
| `696a6e4a` F2 Teil 2 | `44de4431` | unverändert |
| `f04e2aef` Doku | `d0f39102` | |
| `c8e0a489` Bericht | `217c4c84` | dieser Bericht, hier aktualisiert |
| neu | `9ded8e50` | RXPS: `rxps_*` beim Laden auf gültige Bereiche prüfen (`sanitisePrefs`) |
| neu | `c11519b5` | S1: TCXO nicht während des Sendens umstellen |
| neu | `f65be6c9` | K1: Setter nehmen an, was Stock mit gleicher Bedeutung annimmt |
| neu | `0bb89bbf` | K3: überlaufsichere Zeitdifferenzen |
| neu | `e4c49890` | Doku: README und `cli_commands.md` |
| neu | (dieser Commit) | Bericht und Review-Datei im Repo |

### Was getan wurde

* **B1 (Rebase):** siehe Tabelle. Zusammenführung mit `sanitisePrefs()`: neue Funktion `sanitiseRxPowerSavingConfig()` (inline in `RXPowerSaving.h`,
  damit sie auch in `MC_NO_RXPS`-Builds existiert), aufgerufen am Ende von `CommonCLI::sanitisePrefs()` und damit von beiden Ladern.
  `enabled` wird 0 oder 1. Level über 8 und manuelle Zeiten (Level 0) außerhalb 1 ms bis 30 s schalten RXPS **aus** (nie in einen Wert
  umbiegen, den der Betreiber nicht verlangt hat). Eine unbekannte Preamble wird das sichere Profil 16 (wie `normalizeRxPowerSavingConfig`), eine
  Zeit außerhalb des Bereichs der Standardwert. Ob die Zeiten zu SF/BW und zum Funkchip passen, entscheidet weiter `applyRxPowerSavingConfig` beim Start.
  Änderung gegenüber dem ersten Port: ein Level über 8 blieb dort als "gewünscht" stehen und zeigte den Fehler in `get radio.rxps`, jetzt steht RXPS danach auf aus.
  Tests: 3 neue Fälle in `test_rxps_prefs`.
* **S1:** `setRxPowerSaving()` stellt den TCXO nicht mehr in `STATE_TX_WAIT` um. Der ganze Aufruf wird vorgemerkt (`_rx_ps_apply_pending`, der letzte Aufruf gewinnt)
  und in `loop()` ausgeführt, sobald der Sender fertig ist (Ein- und Ausschalten). Der Review-Test ist als echter Test in `test_rxps_wrapper`
  aufgenommen, dazu drei weitere. **Vorher rot** (neue Tests, alter Code): `17 test cases: 3 failed, 13 succeeded`; es schlugen der Review-Test, "Ausschalten während des Sendens"
  und "der letzte Aufruf gewinnt" fehl. **Nachher grün:** `16 test cases: 16 succeeded`.
* **K3:** `millisElapsed()` (`src/helpers/MillisElapsed.h`) kennt den nRF52-Umlauf bei 4.194.304.000 ms. Die einfache `unsigned`-Differenz reicht dort nicht:
  über den Umlauf ist sie um 100.663.296 ms zu groß (der Test zeigt das). Benutzt in `UsbCdcGuard.cpp` (`usb_wait_since`) und `RadioLibWrappers.cpp` (`_nf_last_calib`).
  Test: `test_millis_elapsed.cpp` (4 Fälle). **Nicht geändert:** `_nf_calib_deadline` und die Dispatcher-Zeitgeber rechnen mit `millis()` wie Stock (höchstens eine zu früh beendete 5-s-Messung, einmal alle 48,5 Tage).
* **F2** bleibt wie im Branch (Marcels Entscheidung 10.12.: 0x8B5 auf allen SX1262-Boards). **Unterschied zu Stock**, jetzt in der README genannt: Stock setzt das Register nur
  auf den Boards, die den Patch definieren (Heltec V4 und wenige weitere), dieser Fork auf allen SX1262-Boards, auch mit RXPS aus. Die Wirkung auf Boards ohne die Heltec-Front-End ist nicht gemessen
  (Gerätetest Punkt 11).

### K1: Setter gegen Stock (Host-Test `test_cli_k1_table`, 52 Fälle)

Regel (Marcel): alles annehmen, was Stock mit gleicher Bedeutung annimmt. Abgelehnt wird Müll, Überlauf, außerhalb des Stock-Bereichs und was Stock still anders las, als der Betreiber meint.
Die Spalte "Stock" ist **aus dem Stock-Code abgeleitet** (atoi, atof, Präfixvergleich, `constrain`), nicht gegen eine Stock-Firmware gemessen. "Jetzt" ist die tatsächliche Ausgabe der neuen Parser im Test (`pio test -e native -f test_cli_strict -v` druckt die volle Tabelle).

| Setter | Eingabe | Stock | Jetzt |
|---|---|---|---|
| tx | `20`, `22`, `30`, `-9` | gespeichert | gespeichert |
| tx | `20.0` | 20 | **20** (Dezimalpunkt mit nur Nullen, gleicher Wert) |
| tx | `20.5` | 20 (Hälfte still weg) | abgelehnt |
| tx | `31`, `-10` | gespeichert, beim nächsten Start auf 30 / -9 geklemmt | abgelehnt (Stock-Bereich -9..30) |
| tx | `abc`, leer, `5 6` | 0, 0, 5 | abgelehnt |
| repeat | `on`, `ON`, `On`, `1`, `true` | an | **an** |
| repeat | `off` | aus | aus |
| repeat | `OFF`, `0`, `false` | **an** (nicht, was getippt wurde) | **aus** (die Antwort nennt den Zustand) |
| repeat | `offxyz`, `maybe`, leer | aus / an / an | abgelehnt |
| cad | `on`, `off` | an / aus | an / aus |
| cad | `ON`, `1` | **aus** (nicht, was gemeint war) | abgelehnt |
| lat | `53.5`, `+53.5`, `.5`, `5.35e1` | gespeichert | **gespeichert** (Exponent wieder erlaubt) |
| lat | `53,5` | 53 (Rest still weg) | abgelehnt, Meldung nennt den Dezimalpunkt |
| lat | `53.5abc`, `abc`, `91` | 53.5, 0, 91 | abgelehnt |
| agc.reset.interval | `0`, `17`, `1020` | gespeichert (Antwort zeigt 16 für 17) | gespeichert |
| agc.reset.interval | `5000` | auf 1020 begrenzt, Antwort zeigt es | **1020** (wie Stock, Antwort zeigt es) |
| agc.reset.interval | `-5`, `abc`, `5000000000` | 0 (aus), 0, 1020 | abgelehnt |
| multi.acks | `0`, `1` | gespeichert | gespeichert |
| multi.acks | `2` | gespeichert, läuft mit 2, beim nächsten Start auf 1 | abgelehnt (dokumentiert 0 oder 1) |
| powersaving | `status` | zeigt den Zustand | **zeigt den Zustand** |
| powersaving | `on`, `off` | setzt | setzt |
| powersaving | `onx` | setzt an | abgelehnt |
| powersaving | `ON`, `foo` | zeigt den Zustand | abgelehnt (`Error, on, off or status`) |

Ein Dezimalpunkt mit nur Nullen (`5.0`, `5.`) ist bei allen ganzzahligen Settern wie in Stock die Zahl. Entscheidungen, die ich getroffen habe und die du ändern kannst:
`repeat OFF/0/false` wird als aus angenommen (Stock ließ repeat an), `powersaving ON` wird abgelehnt statt still den Zustand zu zeigen, `multi.acks 2` bleibt abgelehnt.

## 1. Portiert

| Einheit | Neuer Commit | PoC-Quellen | Was |
|---|---|---|---|
| F1 | `172e490b` | 952eb4c2, ceb77d2c | `sx126xWakeUp` (1000 us nach SetSleep, `standby(...,false)`), AGC-Reset weckt den Chip vor den Registerzugriffen |
| F5 | `60bcffa4` | dc089336, 1a2bb278, 016c41b6, 63c985f6 | `CliStrict.h`: Setter lesen Zahlen und on/off ganz, mit Bereichsprüfung, Fehler statt stillem `atoi` |
| F6 | `0c1c84b6` | 2a13c48b, 7583e23c | nRF52: `UsbCdcGuard.cpp` mit `--wrap` auf TinyUSB, USB-Ausgabe hält die Hauptschleife nicht mehr an |
| F3 | `98e3a07f` | 90eace9a, a2a0397c, e4e8f11f | `MonotonicMillis`: Uhr und Uptime springen nicht beim nRF52-`millis()`-Überlauf (4.194.304.000 ms) |
| F4 | `5c7d0d1c` (**verworfen**) | be3f2a29, b032da1d, 9115cd0d | `PrefsFile.h`: `/prefs.json` über Temp-Datei und `rename`. In `main` ist das mit `0d15f901` (`AtomicFile`) besser gelöst, siehe Abschnitt 0 |
| F7 | `5b564adc` | 4af2aab3 | `Ed25519PubkeyCheck`: Verify lehnt Nullschlüssel und unmögliche Signaturen vor dem CC310 ab |
| F2 Teil 1 | `c5ba07fd` | 4b3c87e7, 35a99212 | AGC-Lockup-Register 0x8B5 auf allen SX1262-Boards (Upstream #3824), Register nur nach geglücktem Wake |
| S1 (RXPS) | `2bfc0a89` | fca752ad, cb2134f5, 1f45d266, 2dd31c6b, 19ee288c, dd76a226, 3fde5d0a, 3702fcfe, 80edbd7b | RX-Duty-Cycle SX1262 und LR1110, `set/get radio.rxps`, ab Werk aus |
| F2 Teil 2 | `696a6e4a` | 3b5f880a | 0x8B5 in der Retention-Liste, Nachziehen nach RXPS aus und nach verlorenem Wake |
| Doku | `f04e2aef` | | README und `docs/cli_commands.md` (englisch) |

Der Bericht selbst steht im Commit danach.

RXPS im Detail: nur die geschützten Level 1 bis 8, manuelle Zeiten nur innerhalb der Datenblatt-Bedingung, B2-Fix (Level
oder Preamble über 255 in einer von Hand editierten Datei läuft nicht mehr ins `uint8_t`), resetAGC zerlegt den Duty Cycle
nicht mehr. Prefs-Keys `rxps_en`, `rxps_rx_us`, `rxps_sleep_us`, `rxps_level`, `rxps_preamble` stehen am Ende des
`radio`-Abschnitts.

## 2. Update und Rückweg

Host-Test `test/test_rxps_prefs` (Fälle `UpdateFromAnOldBuildKeepsRxpsOffAndEveryValue`,
`TheSecondSaveWritesTheKeysOffAndChangesNothingElse`, `WayBackToStockIgnoresTheRxpsKeysAndKeepsTheRest`):

* Eine `/prefs.json` ohne `rxps_*` (Stock 1.19 und `repeater-v1.19.0-filter1` schreiben keine) lädt mit `rxps.enabled == 0`.
  Alle anderen Werte (Name, freq, bw, sf, cr, tx, advert_interval, flood_max, loop_detect, agc_int, hash_mode, multi_ack,
  cad) bleiben.
* Das zweite Speichern schreibt die `rxps_*` Keys mit `rxps_en:0`. Schneidet man die Keys wieder heraus, ist die Datei
  Byte für Byte die der alten Version (nichts anderes verschiebt sich).
* Rückweg: ein minimaler Stock-Leser (`ConfigSerializer` ohne `rxps_*`) liest eine Datei mit eingeschaltetem RXPS ohne
  Fehler und behält adv, sf, cr, bw, agc_int. Das ist der gleiche Parser wie in Stock, aber **nicht mit der Stock-Firmware
  auf einem Board** probiert.
* Der Legacy-Pfad `/com_prefs` (`loadPrefsInt`) liest feste Felder und kennt `rxps` nicht, `rxps` bleibt auf dem
  Konstruktorwert aus. Das ist Code-Lesen, kein eigener Test.

## 3. Weggelassen

* S2 (Leerlauf-Gate): laut Auftrag nicht portiert.
* FUOTA-Teile: `FuotaRxps.h`, `rxps_suspend`, `setRxPowerSavingSuspended`, `status.suspended`, `MESHCORE_FUOTA`-Gating,
  `standbyNow`/`restartRecv`/`receivingNow`, Tests `test_fuota_suspend`.
* Release-Grenzen und Werkswerte aus PoC 95912cf5 und ecfbce1a (stehen im Auftrag nicht drin, ändern Werkswerte).
* `fuota_fixed`/clkreboot, Nullkey-Diagnose (PoC), F3 für den Room-Server (913d6468): der Room-Server ist im Fork unverändert.
* `test_fuota_rxps` wurde als `test_rxps_timing` übernommen, es nutzt nichts von FUOTA (nur die Datei hieß so).

## 4. Schon in 1.19

* CC310-Mutex-Workaround (PR #3849) in `src/Identity.cpp`: bleibt zusätzlich zur Vorprüfung aus F7 stehen (Abweichung
  vom PoC, der ihn ersetzt hat).
* `get tx` mit negativem Wert.
* Der AGC-Register-Patch #3824 war in 1.19 **nicht** drin (daher F2).

## 5. Abweichungen vom PoC

* RXPS ist auf STM32WL (`wio-e5-mini_repeater`, `nucleo_wl55jc_repeater`) per `-D MC_NO_RXPS=1` in `[stm32_base]`
  ausgeschaltet, `RXPowerSaving.cpp` und `RXPowerSavingCLI.cpp` sind dort leer, `set radio.rxps` ist "Unknown command".
  Grund: wio-e5-mini hat nur 6660 B Flash frei (main), mit RXPS lief der Flash um 1492 B über. Mit dem Gate wächst es um 2976 B (alle Fixes zusammen), Rest 3684 B.
* `isValidRxPowerSavingPeriod` steht inline in `RXPowerSaving.h`.
* Der Prefs-Test benutzt einen eigenen `print(double)` im Capture-Stream, die Mock-Streams drucken sonst keine Floats.

## 6. Größen gegen main (`2cdd4fe1`), Bytes

Gebaut mit `pio run -e <env>` (`FIRMWARE_VERSION=test`), main in einem eigenen Worktree auf `2cdd4fe1`. "frei" ist der Restflash des Branches.

| Env | Flash main | Flash Branch | Delta | frei (Branch) | RAM main | RAM Branch | Delta |
|---|---|---|---|---|---|---|---|
| RAK_4631_repeater | 503952 | 522608 | +18656 | 292496 | 39288 | 39424 | +136 |
| Heltec_v3_repeater | 1203685 | 1215681 | +11996 | 2126655 | 64304 | 64424 | +120 |
| Heltec_v3_repeater_bridge_espnow | 1214077 | 1225997 | +11920 | 2116339 | 65968 | 66080 | +112 |
| Heltec_ct62_repeater_bridge_espnow | 1187202 | 1199474 | +12272 | 766606 | 57108 | 57220 | +112 |
| wio-e5-mini_repeater | 224060 | 227244 | +3184 | **2132** | 18796 | 18908 | +112 |
| nucleo_wl55jc_repeater | 213652 | 216836 | +3184 | 12540 | 18700 | 18812 | +112 |
| PicoW_repeater | 545080 | 555352 | +10272 | 1013416 | 86996 | 87112 | +116 |
| wio_wm1110_repeater | 381256 | 398184 | +16928 | 412824 | 36140 | 36268 | +128 |
| Tbeam_SX1276_repeater | 1229973 | 1239717 | +9744 | 726363 | 62868 | 62980 | +112 |
| wio-e5-repeater_bridge_rs232 | 219100 | 222276 | +3176 | 7100 | 20648 | 20760 | +112 |

**STM32WL:** `wio-e5-mini_repeater` hat noch **2132 B** Flash frei (99,1 %), im ersten Port 3684 B, im Review-Probemerge 2628 B. Der nächste kleine Fix auf `main` kann es kippen. `wio-e5-repeater_bridge_rs232`: 7100 B frei (96,9 %).
Die K1-Änderung kostete rund 500 B auf STM32WL.

**Matrix:** alle 154 Repeater-Envs aus `release_matrix.py` gebaut: **152 bauen, 2 scheitern**, beide scheitern auch auf `main` `2cdd4fe1` (Flash-Überlauf):
`LilyGo_T3_STM32_repeater` (Branch 7592 B zu groß, main 4408 B) und `LilyGo_T3_STM32_repeater_ina219` (Branch 10872 B, main 7688 B). Der Branch macht beide um 3184 B größer, sie sind schon auf `main` kaputt.
Hinweis zum Lauf: die PlatformIO-Registry hing zeitweise bei Downloads (Verbindung blieb offen ohne Antwort); die Läufe wurden mit Zeitlimit und Wiederholung neu gestartet, am Quellcode wurde dafür nichts geändert.

## 7. Tests

`pio test -e native -e native_rxps_prefs -e native_rxps_wrapper -e native_crypto`: **`369 test cases: 1 skipped, 368 succeeded`**. Der eine Skip ist
`ChannelFilterRealCrypto.OnlyInEnvNativeCrypto` (läuft nur in `native_crypto`), nicht neu. Einzeln: `native_rxps_wrapper` 16 von 16, `native_rxps_prefs` 26 von 26,
`native_crypto` 3 von 3. Neu seit dem ersten Port: `test_cli_k1_table` (K1), `test_millis_elapsed` (K3), 3 Fälle `sanitiseRxPowerSavingConfig`, 4 Fälle S1.
`test_prefs_atomic` (F4) entfällt.

## 8. Gerätetestplan (nichts davon ist gemacht)

1. **Strom messen**, RAK4631 oder Heltec V3 mit Messgerät in der Versorgung: Funkstrom mit `set radio.rxps off` und mit
   `balanced`, je 10 Minuten im Leerlauf. Erst das ergibt, ob RXPS etwas bringt. Der Verbrauch ist **ungemessen**.
2. **Paketverlust** mit `balanced` und `max` gegen `off`: ein zweites Gerät sendet 200 Adverts, auf dem Repeater `stats-packets`
   und `stats-radio` vergleichen. Im PoC stand 0,54 % Verlust bei `balanced`. Mit `int.thresh` ungleich 0 und ohne `cad on` extra messen (H1).
3. nRF52: USB-Port 60 s offen halten, ohne dass ein Terminal liest, und prüfen, dass LoRa weiterläuft (F6).
4. nRF52: Uptime und Uhr nach dem `millis()`-Überlauf (nach 48,5 Tagen Laufzeit) prüfen, kein Sprung (F3); dabei keine verworfene USB-Ausgabe und keine zu frühe Rauschmessung (K3).
5. Strom während `savePrefs` kappen (nRF52 und STM32), danach muss `/prefs.json` lesbar sein. Das testet jetzt `AtomicFile` aus `main` (`0d15f901`), nicht mehr F4.
6. nRF52 mit CC310: Advert mit Nullschlüssel gegen den Patch senden, der Repeater darf nicht hängen (F7).
7. `agc.reset.interval` ungleich 0 auf SX1262, 24 Stunden, kein Hänger und `get radio.rxps` zeigt `err=0` (F1, F2).
8. Mit RXPS an prüfen, dass Bit 0 von Register 0x8B5 nach den Duty-Cycle-Schlafphasen gesetzt bleibt (braucht einen Debug-Build, es gibt keinen CLI-Befehl dafür) (F2 Teil 2).
9. Update von Stock 1.19 und von `repeater-v1.19.0-filter1` über eine laufende Datei: `get radio.rxps` zeigt `desired=off`,
   `get radio` und `get tx` unverändert, dann zurück auf Stock.
10. ESP32-Gegenprobe (Heltec V3): RXPS an und aus, `ver` und Empfang.
11. **F2 auf einem Nicht-Heltec-Board** (RAK4631 oder T114) mit RXPS aus: Empfangsvergleich (RSSI/SNR, empfangene Adverts gleicher Quelle) gegen einen Stock-1.19-Repeater am selben Ort, 24 Stunden.
12. **S1:** Repeater leitet Pakete weiter (zweites Gerät sendet Floods im Sekundentakt), dabei `set radio.rxps balanced` und `off` im Wechsel über Serial; kein Paket darf mitten im Senden abbrechen, `stats-radio` zeigt keine TX-Fehler.
13. **K1:** Skript mit den Befehlen der Tabelle in Abschnitt 0 gegen den Repeater laufen lassen (`set tx 20.0`, `set repeat ON`, `set agc.reset.interval 5000`, `powersaving status` und die Ablehnungen), danach `get`-Werte vergleichen.
14. **RXPS-Datei von Hand kaputt:** `/prefs.json` mit `rxps_level:9` und `rxps_en:1` auf dem Gerät ablegen, nach dem Start muss `get radio.rxps` aus zeigen.

## 9. Offene Punkte

Aus dem Review, **nicht gefixt** (nur geführt):

* **H1:** RXPS an: Kanalprüfung (`isReceivingPacket()`, `int.thresh`-Zweig in `isChannelActive()`) ist in der Schlafphase blind, bei Standard etwa die Hälfte der Zeit. `cad on` fängt es ab. Im Code kommentiert, nicht in der Doku.
* **H2:** Flash auf STM32WL: `wio-e5-mini_repeater` 2132 B frei (Abschnitt 6).
* **H3:** RXPS in Raumserver und Sensor: `NodePrefs` gehört auch ihnen, nur `simple_repeater/MyMesh.cpp` ruft `applyRxPowerSaving`. Nur Repeater werden ausgeliefert.
* **H4:** Bekanntes Rennen `recvRaw` (RXPS an): zwischen `isPacketReady()` und `state = STATE_IDLE` kann `setFlag()` ein Paket melden, das überschrieben wird. Stock hat dieselbe Lücke, mit RXPS ist der Abschnitt länger. Kein Test, Wirkung ungemessen.
* **H5:** F7 Kosten: Rechenzeit und Stack der Vorprüfung auf nRF52 ungemessen (Kommentar nennt 0,5 bis 0,7 KB).

Weitere:

* `_nf_calib_deadline` und die Dispatcher-Zeitgeber rechnen mit rohem `millis()` (wie Stock): am nRF52-Umlauf höchstens eine zu früh beendete 5-s-Messung.
* 0,54 % Paketverlust bei `balanced` im PoC, im Fork nicht erneut gemessen. RXPS auf ESP32: Build ok, Lauf ungeprüft.
* SX1268, LLCC68 und STM32WLx bekommen das Register 0x8B5 nach dem AGC-Reset nicht (nur `CustomSX1262`). Sie hatten es vorher auch nicht.
* F2: Wirkung von 0x8B5 Bit 0 außerhalb der Heltec-Boards ungemessen; die Retention-Liste mit zwei Einträgen ist aus dem PoC übernommen und nicht gegen das Datenblatt geprüft.
* K1: "Stock" in der Tabelle ist aus dem Code abgeleitet, nicht auf einem Gerät mit Stock-Firmware gemessen.
* Stock-Firmware auf einem Board mit einer RXPS-Datei: nur über den baugleichen Parser getestet.
* Das FUOTA-Vorhaben selbst (`rxps_suspend`) hat keine Schnittstelle mehr im Fork.
