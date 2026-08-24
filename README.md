# brainrot-ddnet

Форк DDNet-сервера с игровым режимом **StealTee / Brainrot**.

Игроки покупают, крадут и защищают брейнротов, ставят их на базу, получают
монеты, используют магазин, кастомные оружия и аккаунты.

Репозиторий: https://github.com/Roux-Fam/brainrot-ddnet

## Быстрая установка на Ubuntu Server

Инструкция рассчитана на Ubuntu 22.04/24.04 на VPS или выделенном Linux-сервере.
Собирается только серверная часть, без клиента DDNet.

### 1. Установить зависимости

```bash
sudo apt update
sudo apt install -y \
  git cmake ninja-build build-essential pkg-config python3 \
  libcurl4-openssl-dev libssl-dev zlib1g-dev libsqlite3-dev
```

Если CMake попросит еще какую-то библиотеку, установите соответствующий
`*-dev` пакет и повторите команду конфигурации.

### 2. Скачать проект

```bash
git clone https://github.com/Roux-Fam/brainrot-ddnet.git
cd brainrot-ddnet
```

### 3. Собрать сервер

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCLIENT=OFF \
  -DTOOLS=OFF \
  -DVIDEORECORDER=OFF \
  -DVULKAN=OFF \
  -DAUTOUPDATE=OFF

cmake --build build --config Release --target game-server
cmake --build build --config Release --target braintee_data_sync
```

Серверный бинарник появится здесь:

```text
build/DDNet-Server
```

### 4. Настроить сервер

Создайте конфиг, например `data/myServerconfig.cfg`:

```cfg
sv_name "StealTee Server"
sv_map "steal a braintee"
sv_port 8303
sv_register 0
sv_rcon_password "change_me"
sv_braintee_file "stealtee/stealtees.json"
```

Важные файлы:

| Путь | Назначение |
| --- | --- |
| `data/stealtee/stealtees.json` | Брейнроты, цены, доход и веса спавна |
| `data/stealtee/stealtee.cfg.example` | Пример StealTee-конфига и заметки по тайлам |
| `data/maps/steal a braintee.map` | Основная карта режима |
| `data/autoexec_server.cfg` | Конфиг, который сервер выполняет автоматически |

Аккаунты игроков сохраняются в DDNet storage. На Linux это обычно:

```text
~/.local/share/ddnet/braintee_accounts.sqlite3
```

### База аккаунтов и несколько серверов

Аккаунты хранятся в SQLite, а не в JSON. В базе находятся деньги, DDubles,
VIP, инвентарь, улучшения, кланы, обучение, джейлы и активные сессии.
Старый `braintee_accounts.json` при первом запуске автоматически импортируется
в SQLite и остается на диске как исходная копия.

Два сервера, запущенные от одного пользователя ОС, используют одну базу в
общем DDNet storage. Захват сессии выполняется атомарно, поэтому один аккаунт
нельзя одновременно открыть на двух серверах. Сервер обновляет сессию каждые
10 секунд, а зависшая сессия освобождается через 60 секунд.

SQLite рассчитан на несколько процессов на одном компьютере. Для серверов на
разных VPS нужна общая сетевая СУБД, например MariaDB или PostgreSQL.

### Резервные копии и откат

Сервер автоматически поддерживает снимки базы на 30, 60 и 90 минут назад:

```text
braintee_accounts.backup_30m.sqlite3
braintee_accounts.backup_60m.sqlite3
braintee_accounts.backup_90m.sqlite3
```

Перед откатом обязательно остановите все процессы `DDNet-Server`. На Windows:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\restore_braintee_database.ps1 -Minutes 30
```

На Linux с установленным PowerShell укажите DDNet storage явно:

```bash
pwsh ./scripts/restore_braintee_database.ps1 -Minutes 30 \
  -DatabaseDir /home/braintee/.local/share/ddnet
```

Допустимые значения `-Minutes`: `30`, `60`, `90`. Перед заменой скрипт создает
страховочную копию текущей базы `braintee_accounts.before_restore_*.sqlite3`.

### 5. Запустить сервер

Из корня репозитория:

```bash
./build/DDNet-Server -f myServerconfig.cfg
```

Если игроки подключаются извне, откройте UDP-порты серверов:

```bash
sudo ufw allow 8303:8304/udp
```

## Запуск через systemd

Создайте отдельного пользователя:

```bash
sudo useradd --system --create-home --shell /usr/sbin/nologin braintee
sudo mkdir -p /opt/brainrot-ddnet
sudo chown -R braintee:braintee /opt/brainrot-ddnet
```

Склонируйте или перенесите проект в `/opt/brainrot-ddnet` и соберите его там.
Затем установите шаблон systemd из репозитория:

```bash
sudo cp deploy/braintee@.service /etc/systemd/system/
sudo systemctl daemon-reload
```

Первый инстанс читает `server-rus1.cfg`, использует имя `[RUS - 1]` и порт
`8303`. Второй читает `server-rus2.cfg`, использует `[RUS - 2]` и порт `8304`.
Запустить оба сервера:

```bash
sudo systemctl enable --now braintee@1 braintee@2
sudo systemctl status braintee@1 braintee@2
```

Оба сервиса запускаются от пользователя `braintee`, поэтому используют общую
SQLite-базу аккаунтов и общую защиту от одновременного входа в аккаунт.

Смотреть логи:

```bash
journalctl -u braintee@1 -f
journalctl -u braintee@2 -f
```

## Обновление на Ubuntu

```bash
cd /opt/brainrot-ddnet
git pull
cmake --build build --config Release --target game-server
cmake --build build --config Release --target braintee_data_sync
sudo systemctl restart braintee@1 braintee@2
```

## Сборка на Windows

```powershell
mkdir build
cd build
cmake -G "Ninja" -DCMAKE_BUILD_TYPE=Release ..
ninja
.\DDNet-Server.bat
```

Также в корне есть `build_server.bat`, который собирает только сервер.
Для VS Code подготовлены задачи CMake: кнопка **Build** собирает Release, а
кнопка запуска стартует `DDNet-Server` с `myServerconfig.cfg`.

## Данные StealTee

Главный файл с брейнротами:

```text
data/stealtee/stealtees.json
```

Пример структуры:

```json
{
  "rarity_weights": {
    "Basic": 100,
    "Common": 60,
    "Rare": 28,
    "Epic": 10,
    "Legendary": 3,
    "Mythic": 1,
    "Brainrot God": 1,
    "Secret": 1
  },
  "braintees": []
}
```

Основные поля одного брейнрота:

| Поле | Значение |
| --- | --- |
| `id` | Уникальный id брейнрота |
| `name` | Имя, которое видно в игре |
| `skin` | Скин tee |
| `color_body` | Цвет тела, `0` означает отсутствие кастомного цвета |
| `color_feet` | Цвет ног, `0` означает отсутствие кастомного цвета |
| `rarity` | `Basic`, `Common`, `Rare`, `Epic`, `Legendary`, `Mythic`, `Brainrot God`, `Secret` |
| `cost` | Цена покупки |
| `income_per_second` | Доход в секунду, когда брейнрот стоит на базе |
| `hard_spawn` | Может использоваться редким спавнером и обычной логикой спавна |

Перезагрузить определения без рестарта сервера:

```text
braintee_reload
```

## Команды игрока

```text
/register <login> <password>
/login <login> <password>
/money
/pay <login> <amount>
/home
/team_add <login>
/team_accept
/team_decline
/team_del <login>
/team_leave
```

## RCON-команды

Полезные команды StealTee:

```text
braintee_reload
braintee_spawn [x] [y]
braintee_spawn_id <id> [x] [y]
braintee_give_money <client> <amount>
braintee_set_base <client> <base_id>
braintee_role <login> <none|moderator|headadmin>
```

`braintee_role` сохраняет админ-права на аккаунте. После логина права выдаются
автоматически.

| Роль | Права |
| --- | --- |
| `headadmin` | Полный RCON/admin доступ |
| `moderator` | `ban`, `unban`, `kick`, `mute*`, `unmute*`, `jail`, `unjail`, `vanish`, `status` |
| `none` | Удалить сохраненные админ-права |

В `vanish` модератор не взаимодействует с игроками и брейнротами, проходит
сквозь двери и фриз, а после выключения возвращается в исходную точку. Vanish
виден только персоналу, для которого персонаж отображается полупрозрачным.

## Основные тайлы карты

Основная карта режима:

```text
data/maps/steal a braintee.map
```

Важные тайлы game layer:

| Тайл | Назначение |
| --- | --- |
| `159` | Якорь базы |
| `169` | Верхний тайл двери |
| `170` | Дверь/блокер для проходов базы |
| `154` | Кнопка двери |
| `155` | Слот для брейнрота |
| `156` | Продажа |
| `157` | Rich hook |
| `160` | Обычный спавнер |
| `161` | Hard spawner |
| `162` | Admin spawner |
| `200` | Джейл |

## Основа проекта

Проект основан на [DDNet](https://ddnet.org). Общие параметры сборки DDNet
описаны в [docs/BUILDING.md](docs/BUILDING.md).
