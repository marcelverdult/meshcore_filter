# Review: Branch `t3/port-fuota-fixes-rxps` (FUOTA-Fixes und RXPS)

Gelesen: `git diff e2334fc6..c8e0a489` (Quellen vollständig, Tests nur Überblick), dazu Vergleich mit `main` `2cdd4fe1`.
Nichts am Branch geändert, nichts committet, kein Gerät. Zwei Wegwerf-Experimente (Testfall, Probelauf von Merge und Build)
liefen im Review-Worktree und sind zurückgesetzt (`git merge --abort`, `git checkout`).

**Gesamturteil:** Der Branch ist in sich sauber, RXPS aus ändert den Funkpfad des Wrappers nicht (Beleg unten). Zwei Dinge
müssen vor dem Gerätetest passieren: Rebase auf `main` (F4 ist dort schon besser gelöst) und die TX-Absicherung beim
Einschalten von RXPS. Dazu eine Entscheidung zu F2 (Register auf allen SX1262-Boards).

## Befunde

### Blocker (vor Gerätetest und vor Merge)

**B1. Branch ist veraltet: `main` hat F4 schon, Merge-Konflikt, F4 doppelt und schwächer.**
* Der Branch basiert auf `e2334fc6`. `main` ist auf `2cdd4fe1` und enthält seitdem u. a. `0d15f901` (`src/helpers/AtomicFile.h/.cpp`:
  Temp-Datei, Größenprüfung, `rename`, **Rückfall auf das alte Verhalten, wenn für die zweite Kopie kein Platz ist**),
  `4ce521c6`/`sanitisePrefs()`, `b6e3222a` (`extra_sf` und `disc_mod` in `/prefs.json`), `0d376f49` (CLI-Kopien begrenzt).
* Probe-Merge von `2cdd4fe1` in den Branch: `CONFLICT (content)` in `src/helpers/CommonCLI.cpp` (zwei Stellen: `loadPrefs`
  Zeile 36 und `savePrefs` Zeile 152) und `src/helpers/CommonCLI.h` (Liste der `def(...)` im `RadioPrefs`, `extra_sf` gegen
  `rxps_*`). Sonst automatisch gemergt.
* F4 (`PrefsFile.h`, `prefsSaveAtomic`, `prefsDropStaleTemp`, Test `test_prefs_atomic`, Commit `5c7d0d1c`) ist damit
  überholt. Gegenüber `AtomicFile` fehlt dort der Platz-Rückfall: `PrefsFile.h:49` und `:63` geben `false` zurück, wenn die
  zweite Kopie nicht passt, dann wird gar nichts gespeichert (vorher: `remove` und neu schreiben klappte auch bei vollem
  Flash). Die Temp-Namen sind verschieden (`/prefs.tmp` gegen `/prefs.json.tmp`), also räumt nach einem Wechsel keine der
  beiden Varianten die Leiche der anderen auf (harmlos, aber unsauber).
* Beleg Probe-Auflösung (Konflikte so aufgelöst: `main` für `loadPrefs`/`savePrefs`, beide `def`-Blöcke behalten, `PrefsFile.h`
  nicht mehr eingebunden): `pio run -e wio-e5-mini_repeater` ok, Flash 226748 von 229376 B (98,9 %, **2628 B frei**),
  `pio run -e RAK_4631_repeater` ok (521424 B, 64,0 %), `pio test -e native -e native_rxps_prefs -e native_rxps_wrapper`:
  `356 test cases: 1 skipped, 355 succeeded`.
* Fix: Branch auf `main` rebasen, Commit `5c7d0d1c` (F4) verwerfen, F4-Tests nicht übernehmen (Stromverlust-Testidee ggf. auf
  `AtomicFile` übertragen). Im Gerätetestplan Punkt 5 (Strom kappen) dann gegen `AtomicFile` testen, nicht gegen `PrefsFile`.
  Danach die Flash-Größen neu messen (siehe H2).

### Sollte vor dem Gerätetest gefixt werden

**S1. `setRxPowerSaving()` stellt den TCXO um, auch während das Funkgerät sendet.**
* `src/helpers/radiolib/RadioLibWrappers.cpp:313`: `applyTcxoDelay(enabled)` läuft ohne Prüfung auf `STATE_TX_WAIT`. Im echten
  Treiber ist das `CustomSX1262::setTcxoDelay` (`CustomSX1262.h`): RadioLib `setTCXO()` beginnt mit `standby(RC)`
  (`SX126x_config.cpp:665` ff.), danach `calibrate(ALL)` und `delay(50)`. Alles andere in `setRxPowerSaving` ist gegen
  `STATE_TX_WAIT` abgesichert (Zeile 340, Neustart zurückgestellt), nur dieser Schritt nicht.
* Szenario: Repeater leitet ein Flood-Paket weiter (Sender läuft), in dem Moment kommt `set radio.rxps balanced` über Serial
  oder Remote-Admin (erstes Einschalten, `_rx_ps_tcxo_fast` ist noch `false`). Der Chip geht mitten im Senden nach Standby,
  das Paket ist verloren, `state` bleibt `STATE_TX_WAIT` bis `Dispatcher` nach `outbound_expiry` aufräumt
  (`Dispatcher.cpp:117`, "outbound packed send timed out", zählt als TX-Fehler). Gleiches beim Ausschalten (Rückweg zum
  Stock-Delay). Der Hauptschleife fehlen dazu 50 ms plus Kalibrierzeit.
* Beleg (Testfall im Review-Worktree, nicht committet, in `/private/tmp/claude-501/.../scratchpad/review_tx_tcxo.cpp.inc`):
  ```
  TEST_F(Fixture, ReviewEnablingRxpsWhileTransmittingMustNotTouchTheTcxoOfTheTransmittingChip) {
    w.recvRaw(buf, sizeof(buf));
    ASSERT_TRUE(w.startSendRaw(buf, 4));                  // STATE_TX_WAIT
    EXPECT_TRUE(w.setRxPowerSaving(true, 65625, 60000));
    EXPECT_TRUE(w.tcxo_calls.empty()) << "applyTcxoDelay ran while STATE_TX_WAIT";
  }
  ```
  `pio test -e native_rxps_wrapper`: `test_rxps_wrapper.cpp:292: ...ReviewEnablingRxpsWhileTransmitting...: Failure [FAILED]`,
  `14 test cases: 1 failed, 12 succeeded`.
* Fix: bei `STATE_TX_WAIT` die Umschaltung nur vormerken (`_rx_ps_restart_pending` gibt es schon) und den TCXO-Schritt in
  `loop()` nachholen, sobald der Sender fertig ist. Alternativ im CLI "busy, try again" antworten.

**S2. Entscheidung nötig: F2 schaltet das Register 0x8B5 auf allen SX1262-Boards ein, auch mit RXPS aus.**
* `CustomSX1262.h:10` definiert `SX126X_REGISTER_PATCH` jetzt standardmäßig als 1. In `e2334fc6` hatten es nur sechs Varianten
  gesetzt (`heltec_rc32`, `heltec_t096`, `heltec_tracker_v2`, `heltec_v4`, `heltec_v4_r8`, `rak3401`). Jetzt bekommen es u. a.
  RAK4631, Heltec V3, T114, Xiao, T-Beam, also die Masse der ~100 SX1262-Boards, bei jedem Start, nach jedem AGC-Reset und
  zusätzlich die Retention-Liste (`keepAgcFixInSleep`, schreibt Zähler 2 mit 0x08AC und 0x08B5 nach 0x029F).
* Das ist beabsichtigt (F2, Upstream #3824), aber es heißt: "RXPS aus gleich Stock" gilt für den Wrapper-Pfad, **nicht** für
  das Funkverhalten auf nicht-Heltec-Boards. Wirkung von Bit 0 in 0x8B5 auf Boards ohne die Heltec-FEM ist im Branch
  **nicht gemessen** (Bericht nennt es nur für Heltec V4 und RAK3401 als Herkunft). Die Retention-Liste mit zwei Einträgen ist
  nur aus dem PoC übernommen, **ungeprüft** gegen das Datenblatt hier.
* Fix/Entscheidung: entweder bewusst für alle Boards im Feldtest mitnehmen (dann Gerätetest auf einem RAK4631 oder T114 mit
  Empfangsvergleich, nicht nur Heltec), oder Standard auf 0 setzen und das Flag nur für die bisherigen Varianten lassen.

### Klein

**K1. F5 lehnt jetzt Eingaben ab, die Stock annahm (alle in `src/helpers/CliStrict.h`, Probelauf mit echtem Header):**
* `set tx 20.0` und jede Dezimalzahl (Stock: `atoi` nahm 20), `set tx 31` und `-10` (Stock speicherte, `savePrefs` und Laden
  klemmen später auf -9..30), `set lat 53,5511` (Komma), `set repeat ON`/`On`/`1`/`true` (Stock: `ON` blieb "an" und `off`
  prüfte nur das Präfix), `set agc.reset.interval 5000` (Stock klemmte auf 1020, jetzt Fehler `Error, must be 0-1020`),
  `set multi.acks 2` (Stock ohne Prüfung, Laden klemmt auf 0..1), `powersaving status` (Stock antwortete mit dem Zustand,
  jetzt `Error, on or off`).
* Angenommen wie bisher (Probelauf): `set flood.max 64`, `64\r`, `  64`, `+5`, `set repeat on`/`off`, `set tx 22`, `-9`, `0`,
  `set lat 53.5511`, `.5`, `-9.99`, `set cad on`, `set allow.read.only on`. Abgelehnt wie gewollt: `abc`, leer, `5 6`,
  `65`, `-1`, `1e1`.
* Remote-Admin geht durch dasselbe `CommonCLI::handleCommand`; es gibt keinen zweiten Parser. `\r` und Leerzeichen am Ende
  sind erlaubt.
* Kein Fix nötig, nur wissen: Skripte mit Großbuchstaben oder Dezimalpunkt bei `set tx` laufen jetzt in einen Fehler. In
  `docs/cli_commands.md` steht es nicht als Änderung, die Beschreibung der Setter fehlt dort; ein Satz "Setter sind strikt"
  wäre ehrlich.

**K2. Commit-Text von `5b564adc` (F7) nennt den PoC-Branch `claude/release-119-nullkey`.** Bei einem späteren Push auf
GitHub steht der Name in der Historie. Marcel will Claude dort nicht sichtbar haben. Beim Rebase die Zeile umformulieren
(Commit ist signiert, also neu signieren). Sonst keine Attribution gefunden (`Co-Authored-By` und "Generated" kommen nicht vor).

**K3. Umlaufzähler und `millis()`-Überlauf auf nRF52 (Hinweis, harmlos).** `UsbCdcGuard.cpp:44`/`:56` (`usb_wait_since`) und
`_nf_last_calib` in `RadioLibWrappers.cpp` rechnen mit dem rohen `millis()`, das auf nRF52 bei 4.194.304.000 ms umläuft. Folge
einmal alle 48,5 Tage: eine verworfene USB-Ausgabe beziehungsweise eine Noise-Floor-Messung zu früh. Kein Hänger.

### Hinweis (keine Änderung gefordert)

**H1. RXPS an: Kanalprüfung blind in der Schlafphase.** `isReceivingPacket()` und der `int.thresh`-Zweig in
`isChannelActive()` (`RadioLibWrappers.cpp:449`, `CustomSX1262Wrapper.h:43`) tun nichts, solange BUSY hoch ist. Bei Standard
(rx 65625 us, sleep 60000 us) ist das etwa die Hälfte der Zeit. Der Repeater kann also über ein Paket senden, dessen Präambel
er in der Schlafphase noch nicht gehört hat. `cad on` fängt das ab (`isChannelActive` beendet den Duty Cycle vorher).
Im Code kommentiert, aber nicht in der Doku; im Strom-/Verlusttest mit `int.thresh` ungleich 0 mit bedenken.

**H2. Flash auf STM32WL.** Nach dem Probe-Merge hat `wio-e5-mini_repeater` noch 2628 B frei (Bericht: 3684 B auf alter Basis).
Der nächste kleine Fix auf `main` kann es kippen. `wio-e5-repeater_bridge_rs232`: 96,2 %, 8628 B frei.

**H3. RXPS in Raumserver und Sensor.** `NodePrefs` gehört auch `simple_room_server` und `simple_sensor`, nur
`simple_repeater/MyMesh.cpp` ruft `applyRxPowerSaving`. In den anderen beiden würde `set radio.rxps` sofort wirken, aber
nach dem Neustart nicht angewandt. Nur Repeater werden ausgeliefert, daher ohne Folgen.

**H4. Bekanntes Rennen `recvRaw` (RXPS an).** Zwischen `isPacketReady()` und dem abschließenden `state = STATE_IDLE`
(`RadioLibWrappers.cpp` Ende der INT_READY-Verzweigung) kann `setFlag()` ein neues Paket melden, das dann überschrieben wird.
Stock hat dieselbe Lücke, aber mit RXPS dauert der Abschnitt länger (Standby, Metriken, SPI). Nicht behoben, wie im Bericht.
Kein Test, Wirkung ungemessen.

**H5. F7 Kosten.** Die Vorprüfung (Dekodieren, drei Verdopplungen) läuft vor jedem CC310-Verify. Rechenzeit und Stack
(~0,5 bis 0,7 KB für `ge_p3`/`ge_p1p1`) auf nRF52 sind **ungemessen**; der Kommentar in `Identity.cpp` nennt 4 KB Loop-Stack.

## Geprüft und als korrekt befunden

1. **RXPS aus gleich Stock (Funkpfad).** Zeilenweise gegen `e2334fc6` gelesen: `idle`, `setTxPower`, `resetAGC`
   (`if (_rx_ps_armed) return;` greift nur armed), `loop()` (Abtastung unverändert, `rx_ps_skip` nur bei `_rx_ps_enabled`),
   `startRecv`/`recvRaw` (`startReceiveMode()` ruft bei aus nur `startContinuousReceive()`, also `_radio->startReceive()`;
   bei SX1262 davor `applyPendingAgcFix()`, nur nach verlorenem Wake), `startSendRaw`, `isChannelActive`, `getLastRSSI/SNR`,
   LR1110-Wrapper. Test `native_rxps_wrapper`: `OffReceiveSequenceIsStock`, `OffIdleSendAndAgcAreStock`,
   `OffNoiseFloorSamplingIsStock`, `OffRxpsCallsChangeNothing` bestanden (12 von 12). Abweichungen mit RXPS aus, alle
   beabsichtigt: F1 (+1 ms und Wake im AGC-Reset), F2 (Register, siehe S2), `resetStats()` setzt zusätzlich den Arm-Zähler zurück.
2. **Prefs-Kompatibilität.** Neue Keys `rxps_en`, `rxps_rx_us`, `rxps_sleep_us`, `rxps_level`, `rxps_preamble` am Ende des
   `radio`-Abschnitts (Namen höchstens 13 Zeichen, Grenze `CONFIG_MAX_KEYLEN` 16). Standardwerte als Member-Initialisierer plus
   Konstruktor, vor `loadPrefs`. Dateien von Stock 1.19 und `filter1` ohne die Keys laden mit `rxps.enabled == 0`, alle anderen
   Werte bleiben; Rückweg: der echte `ConfigSerializer` (im Branch unverändert) überliest unbekannte Keys. Test
   `native_rxps_prefs`: 23 von 23 bestanden. Legacy `/com_prefs` (`loadPrefsInt`) liest feste Felder, `rxps` bleibt aus
   (Code gelesen). Handbearbeitete Werte über 255 werden auf 255 geklemmt und von `normalizeRxPowerSavingConfig` abgelehnt (kein
   Überlauf ins `uint8_t`). NodePrefs wächst nur im RAM (+96 bis 112 B laut Bericht), kein Binärformat betroffen.
3. **F7.** `ed25519_pubkey_acceptable` lehnt ab: y >= p, nicht dekodierbar, kleine Ordnung (8P gleich neutral). Tests:
   RFC-8032-Schlüssel, 2000 Zufallsschlüssel alle akzeptiert, 2000 echte Signaturen kanonisch (`native`, 9 Fälle bestanden).
   Ehrliche Schlüssel haben nie kleine Ordnung, ein gültiges Verify wird also nicht abgelehnt. Der Mutex-Workaround in
   `Identity.cpp` steht unverändert dahinter.
4. **F3.** `MonotonicMillis`: Differenz in `uint32_t` auf den Ticks (nRF52, `xTaskGetTickCount`) beziehungsweise `millis()`,
   `getSeconds() = _total / 1024` gleich `getMillis() / 1000` (ganzzahlig exakt). `VolatileRTCClock::setCurrentTime` setzt wie
   vorher zurück. `MyMesh` hat die alten Felder `last_millis`/`uptime_millis` entfernt, nirgends sonst benutzt (grep).
   Test `test_monotonic_millis` 4 von 4.
5. **F6.** Alle 256 nRF52-Umgebungen haben `--wrap=tud_cdc_n_write` und `UsbCdcGuard.cpp` gemeinsam (`pio project config`,
   Gegenprobe: keine Umgebung hat nur eines von beiden), also kein Linkfehler durch fehlende `__wrap_`-Symbole. `Heltec_t114`,
   `Xiao_nrf52` und `RAK_4631` linken. Der Wächter verwirft nur nach 5 ms ohne Fortschritt bei vollem FIFO und nur mit DTR.
   Wirkung auf dem Gerät **ungeprüft** (Gerätetestplan Punkt 3).
6. **F1.** Wake-Folge: 1000 us nach `SetSleep`, NOP mit NSS-Flanke, BUSY bis 3 ms, bis zu drei Versuche; bei Misserfolg bleibt
   alles unberührt (`_agc_fix_pending`). STM32WLx: Hal setzt NSS und BUSY als virtuelle Pins (`Stm32wlHal.cpp`), die Folge
   bleibt dort formal gültig, **ungeprüft auf dem Gerät**. SX1268, LLCC68 und STM32WLx schreiben 0x8B5 weiterhin nicht (vorher nur
   mit gesetztem Define, den nur SX1262-Varianten hatten, also keine Regression).
7. **Plattform-Bedingungen.** `MC_NO_RXPS` nur in `[stm32_base]`; `RXPowerSaving.cpp` und `RXPowerSavingCLI.cpp` sind dort leer,
   `applyRxPowerSaving` liefert `false`, der Header kompiliert weiter (`isValidRxPowerSavingPeriod` inline). Kein Teil ist nur
   auf einer Plattform übersetzt, den andere brauchen (alle Builds unten grün).
8. **RXPS an (nur gelesen, nicht gemessen).** TX beendet den Duty Cycle vorher (`startSendRaw`), CAD ebenfalls, Konfig-Befehle
   (`setParams`, `setTxPower`, `setRxBoostedGainMode`) über `prepareForRadioConfig`, Paket nur bei `RX_DONE`
   (`isPacketReady`), RSSI/SNR zwischengespeichert, Kalibrierfenster alle 60 s mit 5 s Obergrenze, Uhrenüberlauf in den
   Zeitprüfungen mit vorzeichenbehafteter Differenz. Wake-Timing, Strom und Verlust: **ungemessen**.

## Läufe

| Lauf | Ergebnis |
|---|---|
| `pio test -e native -e native_rxps_prefs -e native_rxps_wrapper -e native_crypto` (Branch `c8e0a489`) | `359 test cases: 1 skipped, 358 succeeded` |
| dasselbe plus Experiment S1 (nur `native_rxps_wrapper`) | `14 test cases: 1 failed, 12 succeeded` (der eine Fehler ist der Review-Test) |
| Probe-Merge mit `main` `2cdd4fe1`, drei Test-Umgebungen | `356 test cases: 1 skipped, 355 succeeded` |
| `pio run` Branch: `Heltec_t114_repeater`, `Xiao_nrf52_repeater`, `heltec_v4_repeater`, `RAK_3112_repeater_bridge_espnow`, `Pico2W_repeater`, `wio-e5-repeater_bridge_rs232` | alle `exit=0` (wio-e5 bridge: Flash 96,2 %) |
| `pio run` Probe-Merge: `wio-e5-mini_repeater`, `RAK_4631_repeater` | beide `exit=0` (98,9 % und 64,0 % Flash) |

Der eine Skip ist `ChannelFilterRealCrypto.OnlyInEnvNativeCrypto` (läuft nur in `native_crypto`), nicht neu.

## Ungeprüft

* Alles auf dem Gerät: Strom, Paketverlust, USB-Wächter, Überlauf nach 48 Tagen, Stromverlust beim Speichern, CC310 mit
  Nullschlüssel, 0x8B5 nach Schlaf, ESP32 mit RXPS.
* Die komplette Matrix (154 Envs) und alle 256 nRF52-Envs: nicht gebaut, nur die Stichprobe oben.
* Die Retention-Liste mit zwei Einträgen und die Wirkung von 0x8B5 Bit 0 außerhalb der Heltec-Boards: aus dem PoC übernommen,
  hier gegen kein Datenblatt oder Gerät geprüft.
* Stock-Firmware auf einem Board mit einer RXPS-Datei: nur über den baugleichen Parser getestet (wie im Bericht).
* Teile von `test_rx_power_saving` (89 Fälle) und `test_rxps_timing`: nur überflogen, nicht Zeile für Zeile gegen den Code gehalten.
