# TODO

Форк под российские условия и K803 (полная версия, с IMU).
Задачи выполняются по одной.

Выполненное из этого файла переносилось в `README.md`, `HARDWARE.md`, `COMMANDS.md`,
`FLASHING.md` и `tools/README.md` — здесь только то, что ещё не сделано.

---

## Функциональность ровера

- [x] **NTRIP-клиент на борту** — ESP32 сам тянет RTCM с кастера через Wi-Fi STA,
      настройки (хост, порт, mountpoint, логин/пароль, Wi-Fi STA) — в NVS, правятся
      веб-формой в дашборде. GGA отправляется на кастер для VRS. Реализовано:
      `src/ntrip_client.cpp/h`, HTTP API `/api/settings`, карточка NTRIP в дашборде.
- [x] **Универсальная прошивка с автоопределением приёмника** — на старте порт опрашивается
      и протокол выбирается сам: ComNav / UBX / Unicore (4 среды сборки удалены, осталась
      одна `xiao_esp32c6_ble` + bench `xiao_esp32c6_sim`). Настройки приёмника (протокол,
      baud, порт, UM982 baseline) — в NVS, правятся карточкой Receiver в дашборде.
      Реализовано: `src/gnss_detect.cpp` (диспетчер + пробы), `src/gnss_settings.cpp/h`
      (NVS), `src/gnss_init.cpp` / `gnss_init_ubx.cpp` / `gnss_init_um980.cpp`
      (NVS), HTTP API `/api/gnss`, карточка Receiver в дашборде.
- [ ] **Поддержка Bynav BY5019C (M10) из upstream** — в upstream (коммит `b78accb`,
      тег `v1.1.0`) добавлен чип Bynav BY5019C: преамбула `LOG VERSION`, команды
      `UNLOGALL`, `FIX NONE`, `RTKTYPE ROVER`, `INTERFACEMODE COM2 AUTO BYNAV`,
      `ASSIGNALL` по GPS/BDS/GLO/GAL/QZSS, `NMEATALKER AUTO`, `ECUTOFF 10`,
      NMEA-логи на COM2 (GPGGA/GPRMC/GPVTG 5 Гц; GPGST/GPGSA/GPGSV 1 Гц),
      `INTERFACEMODE COM3 NONE NONE`, `SAVECONFIG`. Особенность: заводской COM2
      не принимает команды — первый boot на COM1 (RX1/TX1), со второго — на COM2
      (RX2/TX2), команды всегда адресуют логи на COM2. В upstream это сделано
      через `GNSS_RECEIVER` и `#if` в `gnss_init.cpp`, у нас другой диспетчер
      (`gnss_detect.cpp` + `gnss_settings` в NVS), поэтому прямой merge даст
      конфликты в `config.h`/`gnss_init.cpp`/`gnss_init.h`/`platformio.ini` —
      переносить как отдельный детектор/инициализатор Bynav (см. также J2
      pinout и двухшаговое подключение в upstream HARDWARE.md).
- [ ] **PPK / запись сырых наблюдений** — логировать RAWX / ComNav RAW / Unicore raw
      на SD-карту или отдавать потоком по Wi-Fi для постобработки.
- [ ] **Настраиваемая частота (5–10 Гц) и профили динамики** — сейчас 1 Гц, для
      движения мало; профили «пеший / авто / лодка» вместо одного `GNSS_UBX_DYNMODEL`.

## Полевые удобства

- [ ] **Буззер на RTK FIX и кнопка «отметить точку»** — когда телефон в кармане
      или экран не видно.
- [ ] **Мониторинг батареи** (ADC на XIAO) с предупреждением о низком заряде
      и deep sleep для автономной работы.
- [ ] **OTA-обновление по Wi-Fi** — не таскать USB в поле.

## Диагностика и надёжность

- [ ] **Нативные сообщения качества для каждого приёмника** — `UBX-NAV-PVT` для
      u-blox, `BESTNAV/BESTPOS` для Unicore; сейчас дашборд читает качество в
      основном из GGA (BESTPOSA — только для ComNav).
- [ ] **Счётчик и CRC RTCM в прошивке** — видеть в дашборде, какие типы коррекций
      приходят и не отбрасываются ли они (без `ws_rtcm_check.py` на ПК).
- [ ] **Boot log и статус по Wi-Fi** — кольцевой буфер логов, доступный из браузера,
      а не только через USB-консоль.
- [ ] **Диагностика антенны и skyplot** — `MON-RF` (short/open), C/N0 по спутникам,
      небо по `GSV`.
- [ ] **Трек и экспорт в дашборде** — запись точек в браузере, экспорт GPX/KML/GeoJSON.

## Качество разработки

- [ ] **C++ unit-тесты парсеров** (`gnss_fix`, UBX, Unicore init) через PlatformIO
      test + CI — сейчас тесты есть только для дашборда (`test_dashboard.mjs`).
- [ ] **Безопасность** — смена пароля AP/WebSocket вместо фиксированного `12345678`,
      WPA2/WPA3.
