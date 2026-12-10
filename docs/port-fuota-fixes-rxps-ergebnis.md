# Port der FUOTA-unabhängigen Fixes und von RXPS in den Filter-Fork: Ergebnis

Branch `t3/port-fuota-fixes-rxps`, Basis `main` `e2334fc6` (Filter-Fork auf Stock `repeater-v1.19.0`).
Quelle: PoC `meshcore-fuota-poc`, `origin/main` `91c425ca`. Alle Commits sind signiert, nichts ist gepusht oder gemergt,
kein Gerät wurde geflasht. **Nichts davon ist auf einem Gerät geprüft.** Geprüft sind Host-Tests und Builds.

Entscheidung (Marcel, 10.12.2026): Fixes und RXPS ab Werk aus. S2 (Leerlauf-Gate) und alle FUOTA-Teile bleiben weg.

## 1. Portiert

| Einheit | Neuer Commit | PoC-Quellen | Was |
|---|---|---|---|
| F1 | `172e490b` | 952eb4c2, ceb77d2c | `sx126xWakeUp` (1000 us nach SetSleep, `standby(...,false)`), AGC-Reset weckt den Chip vor den Registerzugriffen |
| F5 | `60bcffa4` | dc089336, 1a2bb278, 016c41b6, 63c985f6 | `CliStrict.h`: Setter lesen Zahlen und on/off ganz, mit Bereichsprüfung, Fehler statt stillem `atoi` |
| F6 | `0c1c84b6` | 2a13c48b, 7583e23c | nRF52: `UsbCdcGuard.cpp` mit `--wrap` auf TinyUSB, USB-Ausgabe hält die Hauptschleife nicht mehr an |
| F3 | `98e3a07f` | 90eace9a, a2a0397c, e4e8f11f | `MonotonicMillis`: Uhr und Uptime springen nicht beim nRF52-`millis()`-Überlauf (4.194.304.000 ms) |
| F4 | `5c7d0d1c` | be3f2a29, b032da1d, 9115cd0d | `PrefsFile.h`: `/prefs.json` über Temp-Datei und `rename` (nRF52, STM32) |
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

## 6. Größen gegen main (`e2334fc6`), Bytes

Gebaut mit `pio run -e <env>`, main in einem eigenen Worktree.

| Env | Flash main | Flash Branch | Delta | RAM main | RAM Branch | Delta |
|---|---|---|---|---|---|---|
| RAK_4631_repeater | 501728 | 519664 | +17936 | 39224 | 39336 | +112 |
| Heltec_v3_repeater | 1202677 | 1214041 | +11364 | 64240 | 64336 | +96 |
| Heltec_v3_repeater_bridge_espnow | 1213045 | 1224465 | +11420 | 65904 | 66000 | +96 |
| Heltec_ct62_repeater_bridge_espnow | 1186492 | 1198108 | +11616 | 57044 | 57140 | +96 |
| wio-e5-mini_repeater | 222716 | 225692 | +2976 | 18732 | 18824 | +92 |
| nucleo_wl55jc_repeater | 212308 | 215308 | +3000 | 18636 | 18728 | +92 |
| PicoW_repeater | 544296 | 553968 | +9672 | 86932 | 87028 | +96 |
| wio_wm1110_repeater | 379048 | 395256 | +16208 | 36076 | 36188 | +112 |
| Tbeam_SX1276_repeater | 1229073 | 1238269 | +9196 | 62804 | 62900 | +96 |

Alle neun bauen. Zusätzlich gebaut (ohne Baseline): `Heltec_t114_repeater`, `t1000e_repeater`, `ProMicro_repeater` (nRF52,
USB-Guard-Link ok), `Ebyte_EoRa-S3_Repeater` (nach F2 Teil 1). wio-e5-mini hat jetzt 98,4 % Flash (3684 B frei), das ist knapp.
`LilyGo_T3_STM32_repeater` scheitert schon auf main und wurde nicht angefasst.
Die Gesamtmatrix (154 Envs) wurde **nicht** gebaut.

## 7. Tests

`pio test -e native`: `321 test cases: 1 skipped, 320 succeeded`. Der eine Skip ist `ChannelFilterRealCrypto.OnlyInEnvNativeCrypto`
(läuft nur in `native_crypto`), nicht neu. Neue Tests im Env `native`: `test_cli_strict` (14), `test_monotonic_millis` (4),
`test_prefs_atomic` (3), `test_ed25519_pubkey` (9), `test_rx_power_saving` (89 Fälle, inkl. `test_rxps_timing` und `test_sx1262_timer`).
Eigene Envs: `pio test -e native_rxps_wrapper`: 12 von 12 (der echte `RadioLibWrapper` gegen ein Fake-Radio, RXPS aus
macht die Stock-Aufrufe), `pio test -e native_rxps_prefs`: 23 von 23, `pio test -e native_crypto`: 3 von 3.

## 8. Gerätetestplan (nichts davon ist gemacht)

1. **Strom messen**, RAK4631 oder Heltec V3 mit Messgerät in der Versorgung: Funkstrom mit `set radio.rxps off` und mit
   `balanced`, je 10 Minuten im Leerlauf. Erst das ergibt, ob RXPS etwas bringt. Der Verbrauch ist **ungemessen**.
2. **Paketverlust** mit `balanced` und `max` gegen `off`: ein zweites Gerät sendet 200 Adverts, auf dem Repeater `stats-packets`
   und `stats-radio` vergleichen. Im PoC stand 0,54 % Verlust bei `balanced`.
3. nRF52: USB-Port 60 s offen halten, ohne dass ein Terminal liest, und prüfen, dass LoRa weiterläuft (F6).
4. nRF52: Uptime und Uhr nach dem `millis()`-Überlauf (nach 48,5 Tagen Laufzeit) prüfen, kein Sprung (F3).
5. Strom während `savePrefs` kappen (nRF52 und STM32), danach muss `/prefs.json` lesbar sein (F4).
6. nRF52 mit CC310: Advert mit Nullschlüssel gegen den Patch senden, der Repeater darf nicht hängen (F7).
7. `agc.reset.interval` ungleich 0 auf SX1262, 24 Stunden, kein Hänger und `get radio.rxps` zeigt `err=0` (F1, F2).
8. Mit RXPS an prüfen, dass Bit 0 von Register 0x8B5 nach den Duty-Cycle-Schlafphasen gesetzt bleibt (braucht einen Debug-Build, es gibt keinen CLI-Befehl dafür) (F2 Teil 2).
9. Update von Stock 1.19 und von `repeater-v1.19.0-filter1` über eine laufende Datei: `get radio.rxps` zeigt `desired=off`,
   `get radio` und `get tx` unverändert, dann zurück auf Stock.
10. ESP32-Gegenprobe (Heltec V3): RXPS an und aus, `ver` und Empfang.

## 9. Offene Punkte

* `recvRaw`-Race im RXPS-Pfad (aus dem PoC bekannt, dort ungelöst).
* 0,54 % Paketverlust bei `balanced` im PoC, im Fork nicht erneut gemessen.
* RXPS auf ESP32 ungeprüft (Build ok, Lauf nicht).
* SX1268, LLCC68 und STM32WLx bekommen das Register 0x8B5 nach dem AGC-Reset nicht mehr geschrieben (der PoC schreibt es
  nur über `CustomSX1262`). Diese Chips hatten das Register vor F2 auch nicht, es ist also keine Verschlechterung, aber es
  deckt dort nicht ab, was F2 für SX1262 tut.
* F3: `millisHasNowPassed` und die Dispatcher-Zeitgeber laufen weiter über das rohe `millis()` (wie in Stock), nur Uhr und
  Uptime sind umgestellt.
* F4 (atomares `savePrefs`) ist nur am Modell getestet (Stromverlust vor jedem Schritt), nicht am echten littlefs.
* wio-e5-mini hat nur noch 3684 B Flash frei.
* Das FUOTA-Vorhaben selbst (`rxps_suspend`) kann später auf RXPS aufsetzen, hat aber keine Schnittstelle mehr im Fork.
