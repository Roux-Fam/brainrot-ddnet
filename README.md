# brainrot-ddnet

Форк DDNet-сервера с игровым режимом **BrainTee / Brainrot**.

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
sv_name "BrainTee Server"
sv_map "steal a braintee"
sv_port 8303
sv_register 0
sv_rcon_password "change_me"
sv_braintee_file "braintee/braintees.json"
```

Важные файлы:

| Путь | Назначение |
| --- | --- |
| `data/braintee/braintees.json` | Брейнроты, цены, доход и веса спавна |
| `data/braintee/braintee.cfg.example` | Пример BrainTee-конфига и заметки по тайлам |
| `data/maps/steal a braintee.map` | Основная карта режима |
| `data/autoexec_server.cfg` | Конфиг, который сервер выполняет автоматически |

Аккаунты игроков сохраняются в DDNet storage. На Linux это обычно:

```text
~/.local/share/ddnet/braintee_accounts.json
```

### 5. Запустить сервер

Из корня репозитория:

```bash
./build/DDNet-Server -f myServerconfig.cfg
```

Если игроки подключаются извне, откройте UDP-порт `8303`:

```bash
sudo ufw allow 8303/udp
```

## Запуск через systemd

Создайте отдельного пользователя:

```bash
sudo useradd --system --create-home --shell /usr/sbin/nologin braintee
sudo mkdir -p /opt/brainrot-ddnet
sudo chown -R braintee:braintee /opt/brainrot-ddnet
```

Склонируйте или перенесите проект в `/opt/brainrot-ddnet`, соберите его там, а
затем создайте файл `/etc/systemd/system/braintee.service`:

```ini
[Unit]
Description=BrainTee DDNet Server
After=network.target

[Service]
Type=simple
User=braintee
Group=braintee
WorkingDirectory=/opt/brainrot-ddnet
ExecStart=/opt/brainrot-ddnet/build/DDNet-Server -f myServerconfig.cfg
Restart=on-failure
RestartSec=5

[Install]
WantedBy=multi-user.target
```

Включить и запустить сервис:

```bash
sudo systemctl daemon-reload
sudo systemctl enable --now braintee
sudo systemctl status braintee
```

Смотреть логи:

```bash
journalctl -u braintee -f
```

## Обновление на Ubuntu

```bash
cd /opt/brainrot-ddnet
git pull
cmake --build build --config Release --target game-server
cmake --build build --config Release --target braintee_data_sync
sudo systemctl restart braintee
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

## Данные BrainTee

Главный файл с брейнротами:

```text
data/braintee/braintees.json
```

Пример структуры:

```json
{
  "rarity_weights": {
    "Basic": 20,
    "Common": 25,
    "Rare": 20,
    "Epic": 15,
    "Legendary": 12,
    "Mythic": 8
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
| `rarity` | `Basic`, `Common`, `Rare`, `Epic`, `Legendary`, `Mythic` |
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

Полезные команды BrainTee:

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
| `moderator` | Только модерация: mute, ban, kick |
| `none` | Удалить сохраненные админ-права |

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

## Основа проекта

Проект основан на [DDNet](https://ddnet.org). Общие параметры сборки DDNet
описаны в [docs/BUILDING.md](docs/BUILDING.md).
