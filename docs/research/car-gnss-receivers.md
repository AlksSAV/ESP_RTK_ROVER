# Подключение внешних GNSS-приёмников к автомобилям

**Дата исследования:** 2026-12-19  
**Вопрос:** можно ли сейчас подключать GNSS-приёмники к автомобилям, в частности к китайским машинам.

---

## Краткий ответ

**Да, это реально и уже массово делается на автомобилях с головными устройствами (ГУ) на Android — прежде всего на китайских марках** (Geely, Haval/Tank, Chery/Jetour/Omoda/Jaecoo, BYD, Changan и др.).

Внешний GNSS-приёмник подключается к ГУ по **USB, Bluetooth или Wi-Fi**, а установленное на ГУ приложение-посредник подменяет системную геолокацию Android (механизм *mock location*). В результате Яндекс.Навигатор, 2ГИС и другие навигаторы получают координаты так, как будто в машине есть штатный GPS.

Это **не штатная функция автомобиля**, а доработка через Android-ГУ:

- в России у части Geely (Monjaro, Atlas) штатный блок TCAM с GNSS отсутствует, хотя в машинах параллельного импорта он есть ([Habr, 2024](https://habr.com/ru/articles/847304/));
- китайские ГУ на Android допускают установку сторонних APK, а на многих включается ADB/режим разработчика;
- Android официально поддерживает приложения-подстановки геолокации: *Developer options → Select mock location app* ([Android Developers](https://developer.android.com/studio/debug/dev-options)).

---

## 1. Что именно подключают

- **Внешний GNSS-модуль/приёмник** с выводом NMEA 0183: GPS / ГЛОНАСС / Galileo / BeiDou. Обычно это u-blox M8/M9/M10, Unicore, CASIC, MediaTek, Airoha, SiRF и др.
- **RTK-приёмники** — тоже встречаются: u-blox ZED-F9P/NEO-F9P/F9R, Unicore UM980/UM981/UM982, Septentrio mosaic-X5, Allystar и др. ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).
- **Телефон как источник GNSS** — по Wi-Fi/Bluetooth через приложения GPS Tether, GNSS Share, Car GNSS Companion, GPS Server (iOS) ([MonjaroDev](https://sites.google.com/kuratov.ru/monjarodev/%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F-%D1%81%D1%82%D1%80%D0%B0%D0%BD%D0%B8%D1%86%D0%B0), [Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).

**Способы подключения:**

| Интерфейс | Что нужно | Примеры |
|---|---|---|
| USB | USB-host/OTG на ГУ, драйверы USB-serial | CDC-ACM (u-blox, CH9102, CH343), CH340/CH341A, CP2102/05/08, FTDI, PL2303 |
| Bluetooth | Классический SPP или BLE | u-blox M10, Nordic UART, HM-10, Microchip |
| Wi-Fi / TCP | ESP32-мост, роутер или телефон-компаньон | HWGPS, GNSSme, телефон с Companion |

Подробный список поддерживаемых USB-переходников и приёмников — на странице [Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html).

---

## 2. Почему это работает именно на китайских автомобилях

1. **ГУ на Android.** У большинства китайских марок головное устройство построено на Android (GKUI, Flyme Auto, ECARX, DiLink и др.), что даёт стандартные Android-API, включая `LocationManager` и механизм mock location.
2. **Возможность установки APK.** На Geely Monjaro, например, через инженерное меню включается ADB; сообщество ставит на ГУ любые приложения и сервисы ([Habr, 2024](https://habr.com/ru/articles/847304/), [MonjaroDev](https://sites.google.com/kuratov.ru/monjarodev/%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F-%D1%81%D1%82%D1%80%D0%B0%D0%BD%D0%B8%D1%86%D0%B0)).
3. **Штатный GNSS есть не всегда.** В официально продаваемых в РФ Geely Monjaro/Atlas навигация отсутствует; по словам владельца, в Monjaro выпилен блок TCAM (GNSS/телематика), который есть в машинах параллельного импорта ([Habr, 2024](https://habr.com/ru/articles/847304/)).
4. **Mock location — штатный механизм Android.** В настройках для разработчиков есть пункт *Select mock location app*: «Use this option to fake the GPS location of the device to test whether your app behaves the same in other locations» ([Android Developers](https://developer.android.com/studio/debug/dev-options)). Приложение-мост выбирается как источник фиктивного местоположения и отдаёт координаты всем навигаторам.
5. **Дополнительные данные автомобиля.** Некоторые ГУ отдают скорость, угол руля, передачу и колёсные датчики через штатные Android-сервисы (ECARX, Desay CarInfo, GInput) или через OBD-II-адаптер ELM327. Это позволяет вести позицию в тоннелях и без спутников; данные читаются **только на чтение** ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).

---

## 3. Конкретные решения

### 3.1 HWGPS — аппаратный GNSS-модуль для штатного ГУ

Сайт: [hwgps.ru](https://hwgps.ru/)

- **Железо:** GNSS-чип **u-blox MAX-M10S**, микроконтроллер **ESP32**, размеры 53 × 30 × 16 мм.
- **Питание:** 12 В или 5 В (USB-C).
- **Подключение к ГУ:** **Bluetooth LE / USB**.
- **Характеристики:** GPS + ГЛОНАСС + BeiDou + Galileo; точность «около 1 м в реальной езде»; частота до 10 Гц; холодный старт < 30 с, горячий < 5 с; OTA-обновления.
- **Совместимость:** 11 марок, 49+ моделей — Geely, Haval/Tank, Chery/Jetour/Tenet/Jaecoo, Volga, Livan, Belgee, Soueast, Lynk & Co, Zeekr, GAC, Toyota.
- **Прошивки/оболочки ГУ:** GMCust, ENCARS, Mconfig+, Monji_v3, Monguard, SnickPro, EuropeCar ETS Auto, GUHub, Lunaris, FreeTuga001, GAS, Android, Jolion Magic, Cherry Inside, DriveLabs, Zeekr Info Hub, QuickTool, FIY+Hiworld TYF2.20.
- **Автономная навигация:** при потере спутников модуль продолжает вести машину по датчикам автомобиля (не на всех моделях; требуется дополнительное оборудование/ПО).

### 3.2 GNSSme — Wi-Fi GNSS-модуль

Сайт: [gnssme.ru](https://gnssme.ru/), инструкция по настройке: [gnssme.ru/setup/application](https://gnssme.ru/setup/application/)

- **Железо:** **u-blox NEO-M8N**, Wi-Fi 2,4 ГГц (WPA/WPA2), корпус 35 × 15 × 63 мм.
- **Характеристики:** GPS / ГЛОНАСС / Galileo; до 32 каналов; точность до 0,6 м; старт модуля 7 с, фикс от 8 с; до 5 запомненных Wi-Fi-сетей.
- **Требования:** ГУ на **Android 9+** с возможностью установки сторонних приложений.
- **Проверенные модели:** Geely Monjaro, Preface, Tugella, Atlas NEW, Okavango, Cityray; Belgee X50; Jaecoo J7/J8; Knewstar; Volga K40/K50/C50; Voyah Free.
- **Plug&Play-адаптеры:** Geely Monjaro, Preface, Tugella, Cityray, Knewstar, Volga K50/C50.
- **Установка:** APK на ГУ → в настройках Android выбрать GNSSme в «фиктивных местоположениях» → включить сервис и автозапуск.
- **Связь с HWGPS:** GNSSme описывается как развитие Wi-Fi-версии HWGPS; владельцам HWGPS доступен переход на новое ПО без покупки устройства.

### 3.3 Car GNSS Bridge — приложение-«мост» для Android-ГУ

Страница проекта: [pavlov-nikolay.ru](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)  
Английская версия: [pavlov-nikolay.ru/en](https://www.pavlov-nikolay.ru/projects/car-gnss-bridge/en.html)

- **Требования:** ГУ на **Android 4.4+**.
- **Источники координат:** встроенный приёмник ГУ, внешний приёмник (USB / Bluetooth / Wi-Fi), телефон с Car GNSS Companion, до трёх приёмников одновременно.
- **Поддерживаемые приёмники:** u-blox M8/M9/M10/F9P/F10, Unicore UM980/981/960/982 и др., CASIC ATGM336H, MediaTek MT3333/3339, Airoha AG3335/AG3352, SiRF III/IV, Septentrio mosaic-X5, Allystar, HWGPS, GNSSme, а также любой NMEA-приёмник.
- **USB-переходники:** CDC-ACM (u-blox, CH9102, CH343), CH340/CH341A, CP2102/05/08, FTDI, PL2303; автоопределение скорости 115200 / 9600 / 38400 / 4800 / 57600 / 230400 / 460800 бод.
- **Bluetooth:** классический SPP и BLE (u-blox M10, Nordic UART, HM-10, Microchip); SPP сопрягается один раз, BLE — без сопряжения.
- **TCP:** Wi-Fi-мост на ESP32 или роутер.
- **Машины (на 10.12.2026):** 63 конфигурации — Geely (20), Volga (2), Belgee (5), Knewstar (1), Livan (2), Lynk & Co (3), Haval (6), Tank (3), Chery (6), Jaecoo (1), Omoda (1), Tenet (1), Jetour (6), Soueast (3), BYD (1), Evolute (1), Voyah (1), GAC/Aito/Bestune (3), Changan (3), BAIC (3). Отдельно поддерживаются неоригинальные ГУ (Teyes/FYT, DUDU OS, Autochips, KSW, Rockchip) и приставки CarPlay AI Box.
- **Как отдаёт координаты:** через фиктивное местоположение Android либо напрямую по локальному TCP (сборки «Навигатор GNSS» / «Яндекс Карты GNSS» без Google-сервисов, mHUD/mNavi на Monjaro).
- **ADB-команды, которые могут понадобиться:** `appops set ru.monjaro.cargnssbridge android:mock_location allow`, `SYSTEM_ALERT_WINDOW`, `GET_USAGE_STATS`, `pm grant ... android.car.permission.CAR_SPEED`.
- **Дополнительно:** проверка спутников по орбитам/времени/Galileo OSNMA (защита от спуфинга), ведение по датчикам и графу дорог при потере спутников, карты 116 стран, Wi-Fi-точки (2,75 млн).
- **RTK-нюанс:** приёмники F9P/UM982/Septentrio поддерживаются для чтения NMEA и настройки, но сам мост не является RTK-клиентом. Для UM982 прямо указано: «курс по второй антенне и RTK мост не использует». Для сантиметровой точности нужны поправки (например, NTRIP) и настройка приёмника отдельно.

### 3.4 Универсальные Android-приложения

- **UsbGps4Droid** — USB/Bluetooth GPS → mock location; открытый исходный код (GPL-3.0), Android 2.0+ ([GitHub: HvB/UsbGps4Droid](https://github.com/HvB/UsbGps4Droid); поддерживаемый форк — [freshollie/UsbGps4Droid](https://github.com/freshollie/UsbGps4Droid)).
- **GNSS Master** — подключение внешнего приёмника через USB (OTG), Bluetooth, BLE и TCP/IP ([Google Play](https://play.google.com/store/apps/details?id=com.gnssmaster)).
- **Bluetooth GNSS** — Bluetooth-приёмник на Android ([RuStore](https://www.rustore.ru/catalog/app/com.clearevo.bluetooth_gnss)).
- **GPS Tether / GNSS Share** — передача координат с телефона на ГУ ([MonjaroDev](https://sites.google.com/kuratov.ru/monjarodev/%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F-%D1%81%D1%82%D1%80%D0%B0%D0%BD%D0%B8%D1%86%D0%B0)).

### 3.5 Штатные и заводские варианты

- В машинах параллельного импорта Geely Monjaro есть блок **TCAM** с GNSS/телематикой; в официальных российских машинах его нет ([Habr, 2024](https://habr.com/ru/articles/847304/)).
- Некоторые ГУ имеют **встроенный GNSS-приёмник** и антенну. Car GNSS Bridge умеет читать его NMEA, а если приёмника нет — берёт координаты Android ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).
- **Штатный разъём GPS-антенны** — это RF-вход встроенного приёмника, а не USB. Для отдельного внешнего приёмника нужен USB/BT/Wi-Fi-интерфейс или замена/дооснащение ГУ.
- Для машин без Android-ГУ встречается вариант с **CarPlay AI Box** (Android-приставка в разъём CarPlay): в неё тоже можно установить приложение и подключить внешний GNSS ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).

---

## 4. Как это работает технически

Типовая цепочка:

```
GNSS-приёмник (NMEA 0183 / UBX)
        │  USB / Bluetooth SPP/BLE / Wi-Fi TCP
        ▼
Головное устройство (Android)
        │  приложение-мост: mock location или локальный TCP
        ▼
Яндекс.Навигатор / 2ГИС / другие навигаторы
```

1. **Приёмник** выдаёт NMEA-фразы (GGA, RMC, GSA, GSV, VTG и т.п.) или бинарный UBX (u-blox). Скорость порта обычно 4800–115200 бод; Car GNSS Bridge подбирает её автоматически ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).
2. **Приложение-мост** читает поток, при необходимости настраивает приёмник (в оперативной памяти) и передаёт координаты в Android как фиктивное местоположение. Для этого оно получает право `android:mock_location` — через настройки разработчика или ADB-команду `appops set ... android:mock_location allow` ([Android Developers](https://developer.android.com/studio/debug/dev-options), [Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).
3. **Навигатор** запрашивает геолокацию у Android и получает координаты моста. В специальных сборках навигаторов (без Google-сервисов) мост может отдавать координаты напрямую по локальному TCP ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).
4. **Данные автомобиля** (скорость, угол руля, передача, колёса) читаются через штатные Android-сервисы (ECARX, Desay CarInfo, GInput) или через ELM327 в OBD-II. Это позволяет продолжать ведение в тоннелях и при глушении; запись в CAN не производится ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).

---

## 5. Ограничения и риски

- **Не штатная функция.** Нужна возможность установки сторонних APK и/или ADB. На закрытых системах (HarmonyOS без APK, CarPlay-only, Android Automotive с блокировками) это может быть невозможно.
- **Требования к ГУ.** Android 4.4+ (Car GNSS Bridge) или Android 9+ (GNSSme); USB-host/OTG для USB-приёмников; наличие драйверов USB-serial; свободный Bluetooth SPP или BLE; Wi-Fi-сеть для Wi-Fi-модулей.
- **Mock location — тестовый механизм Android.** Некоторые приложения могут игнорировать фиктивные координаты; для них нужны специальные сборки навигаторов, умеющие TCP.
- **Точность.** Обычные GNSS-модули дают порядка 1 м; RTK-приёмники (F9P и др.) требуют поправок (NTRIP) и настройки. Car GNSS Bridge не использует RTK-режим UM982; навигатор дополнительно привязывает позицию к дороге.
- **Штатный приёмник может быть хуже внешнего.** В кейсе на Habr внешняя антенна в «плавнике» дала точность менее 1 м вместо 4–6 м со штатной ([Habr, 2024](https://habr.com/ru/articles/847304/)).
- **Play Protect** может предупреждать при установке APK не из Google Play; приложения запрашивают «рискованные» разрешения (точное местоположение в фоне, подстановка местоположения, автозапуск, обновление вне магазина) ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).
- **Конфликты приложений.** Если установлено несколько навигационных оболочек (например, Chery Inside), в одной из них может понадобиться отключить собственный «внешний GPS», чтобы навигатор получал координаты моста ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).
- **Безопасность и гарантия.** Вмешательство в проводку и установка стороннего ПО — на усмотрение владельца; данные машины читаются только на чтение, но установка ПО на ГУ может влиять на гарантию.

---

## 6. Что это значит для ESP_RTK_ROVER

Наш ровер (XIAO ESP32C6 + K803 / F9P / X20P / UM980 / UM982) отдаёт NMEA по **BLE Nordic UART Service (NUS)** и по Wi-Fi (WebSocket-дашборд). Car GNSS Bridge заявляет поддержку **BLE Nordic UART** и **TCP** для NMEA-приёмников ([Car GNSS Bridge](https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html)).

**Потенциальный сценарий (требует проверки на конкретном ГУ):**

1. Ровер работает как обычно, тянет поправки NTRIP и отдаёт NMEA по BLE NUS.
2. На Android-ГУ устанавливается Car GNSS Bridge (или аналог), в качестве приёмника выбирается BLE-устройство ровера.
3. ГУ получает координаты через mock location; навигатор показывает позицию.

**Ограничения этого сценария:**

- Car GNSS Bridge поддерживает NUS как транспорт, но конкретная совместимость с нашим ровером (имя, сервис, формат потока, скорость) не проверялась.
- ComNav K803 нет в списке приёмников Car GNSS Bridge; но мосту важен NMEA-поток, а не модель приёмника, поэтому при BLE-подключении это может быть несущественно — нужна практическая проверка.
- RTK-точность на экране навигатора зависит от того, получает ли приёмник поправки (наш ровер получает) и как навигатор фильтрует/привязывает позицию к дороге. Сам Car GNSS Bridge RTK не настраивает.
- Питание ровера в автомобиле: 12 В → 5 В (USB-C), антенна на крыше/в плавнике.

---

## Источники

Дата обращения ко всем источникам: **2026-12-19**.

1. **Car GNSS Bridge — приложение для мультимедиа автомобиля** (Н. Павлов).  
   <https://pavlov-nikolay.ru/projects/car-gnss-bridge/index.html>  
   Использовано: требования Android 4.4+, поддерживаемые приёмники и USB-переходники, 63 конфигурации автомобилей, ADB-команды, описание mock location/TCP, RTK-оговорка по UM982, список приставок CarPlay AI Box.
2. **Car GNSS Bridge — English version.**  
   <https://www.pavlov-nikolay.ru/projects/car-gnss-bridge/en.html>
3. **HWGPS — GPS-модуль для штатной навигации Geely, Haval, Tank, Chery, Jetour.**  
   <https://hwgps.ru/>  
   Использовано: u-blox MAX-M10S + ESP32, BLE/USB, 12 В/5 В, 10 Гц, 49+ моделей, прошивки ГУ, автономная навигация.
4. **GNSSme — беспроводной Wi-Fi GNSS-модуль.**  
   <https://gnssme.ru/>  
   Использовано: u-blox NEO-M8N, 0,6 м, Wi-Fi 2,4 ГГц, Android 9+, совместимые модели, Plug&Play-адаптеры.
5. **GNSSme — настройка приложения на ГУ.**  
   <https://gnssme.ru/setup/application/>  
   Использовано: установка APK, выбор в «фиктивных местоположениях», автозапуск.
6. **Habr — «Когда в автомобиле нет системы GNSS…» (avstepanov, 02.10.2024).**  
   <https://habr.com/ru/articles/847304/>  
   Использовано: Geely Monjaro без навигации, ADB через инженерное меню, MSP, UsbGps4droid, USB-GNSS GN-803G (u-blox 8), gpstether, HWGPS (u-blox M8N + ESP), AGPS, точность с внешней антенной.
7. **MonjaroDev — сообщество и приложения для Geely Monjaro.**  
   <https://sites.google.com/kuratov.ru/monjarodev/%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F-%D1%81%D1%82%D1%80%D0%B0%D0%BD%D0%B8%D1%86%D0%B0>  
   Использовано: MSP, MConfig+, GPS Tether MOD, GNSS Share, ADB shell.
8. **Android Developers — Configure on-device developer options.**  
   <https://developer.android.com/studio/debug/dev-options>  
   Использовано: пункт *Select mock location app* и его официальное описание.
9. **UsbGps4Droid (HvB) — USB GPS for Android.**  
   <https://github.com/HvB/UsbGps4Droid>  
   Использовано: USB/Bluetooth GPS → mock location, GPL-3.0, поддержка Android 2.0+.
10. **UsbGps4Droid (freshollie) — maintained fork.**  
    <https://github.com/freshollie/UsbGps4Droid>
11. **GNSS Master — Google Play.**  
    <https://play.google.com/store/apps/details?id=com.gnssmaster>  
    Использовано: USB OTG / Bluetooth / BLE / TCP.
12. **Bluetooth GNSS — RuStore.**  
    <https://www.rustore.ru/catalog/app/com.clearevo.bluetooth_gnss>
13. **u-blox ZED-F9P Product Summary.**  
    <https://content.u-blox.com/sites/default/files/ZED-F9P_ProductSummary_UBX-17005151.pdf>  
    Использовано: многодиапазонный RTK-приёмник с сантиметровой точностью.
