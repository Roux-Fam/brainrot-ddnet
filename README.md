# brainrot-ddnet

Форк **DDNet-сервера** с игровым режимом **BrainTee / Brainrot** (Steal a Braintee): игроки покупают и крадут brainrot'ов, ставят их на базу, фармят монеты, защищают базу дверью и могут играть в команде.

Репозиторий: **https://github.com/ATHStudioo/brainrot-ddnet**

---

## Что нужно доделать

1. **Исправить логин аккаунтов** и добавить **защиту от одновременного входа** — один аккаунт не должен быть залогинен на двух игроках сразу.
2. **Добавить новых brainrot'ов** в `data/braintee/braintees.json`.
3. **Исправить ID brainrot'ов** — перейти на числовые id `0`, `1`, `2`, … вместо строковых slug (`tung_tung_sahur` и т.д.).

---

## Сборка (Windows)

```powershell
cd build
cmake -G "Ninja" -DCMAKE_BUILD_TYPE=Release ..
ninja
.\DDNet-Server.bat
```

Перед первой сборкой создайте папку `build`, если её нет:

```powershell
mkdir build
cd build
cmake -G "Ninja" -DCMAKE_BUILD_TYPE=Release ..
ninja
```

Альтернатива из корня репозитория: `build_server.bat` (собирает только сервер).

---

## Запуск сервера

1. Соберите проект (см. выше).
2. Положите конфиг сервера в корень (пример: `myServerconfig.cfg`).
3. Запустите:

```powershell
cd build
.\DDNet-Server.bat
```

Минимальный конфиг (`myServerconfig.cfg`):

```cfg
sv_name "BrainTee test server"
sv_map "steal a braintee"
sv_port 8303
sv_register 0
sv_braintee_file "braintee/braintees.json"
```

Аккаунты игроков сохраняются в `%APPDATA%/DDNet/braintee_accounts.json`.

---

## `data/braintee` — все brainrot'ы

| Файл | Назначение |
|------|------------|
| `braintees.json` | Список всех brainrot'ов, редкости и веса спавна |
| `braintee.cfg.example` | Пример конфига и описание тайлов карты |

### Настройка `sv_braintee_file`

В конфиге сервера:

```cfg
sv_braintee_file "braintee/braintees.json"
```

Путь относительно папки `data/`. После изменения JSON можно перезагрузить без рестарта: rcon-команда `braintee_reload`.

### Формат `braintees.json`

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
  "braintees": [ ... ]
}
```

**`rarity_weights`** — веса редкости при случайном спавне (чем больше число, тем чаще выпадает эта редкость).

**Поля одного brainrot'а:**

| Поле | Значение |
|------|----------|
| `id` | Уникальный идентификатор (сейчас строка; планируется `0`, `1`, `2`, …) |
| `name` | Имя над головой |
| `skin` | Скин тее (например `default`, `oldschool`) |
| `color_body` | Цвет тела (число RGB, например `16711680` = красный) |
| `color_feet` | Цвет ног (то же) |
| `rarity` | `Basic`, `Common`, `Rare`, `Epic`, `Legendary`, `Mythic` |
| `cost` | Цена покупки |
| `income_per_second` | Доход в секунду, когда brainrot стоит на базе |
| `rainbow_chance` | Шанс радужного варианта (0–100) |
| `hard_spawn` | `true` — только с hard-spawner / редкий пул; `false` — обычный спавн |

### Команды игрока (чат)

- `/register <login> <password>` — регистрация
- `/login <login> <password>` — вход
- `/money` — баланс
- `/pay <login> <amount>` — перевод
- `/team_add`, `/team_accept`, `/team_decline`, `/team_del`, `/team_leave` — команда
- `/home` — переключить респawn: спавн карты / своя база

### RCON / тест

- `braintee_reload` — перечитать `braintees.json`
- `braintee_spawn [x] [y]` — случайный спавн
- `braintee_spawn_id <id> [x] [y]` — спавн по id
- `braintee_give_money <client> <amount>`
- `braintee_set_base <client> <base_id>`

---

## `data/maps` — карта

Основная карта режима: **`steal a braintee.map`**.

**При каждой замене карты** кладите новый `.map` файл в `data/maps/` и укажите имя в конфиге:

```cfg
sv_map "steal a braintee"
```

(без расширения `.map`)

На карте должны быть тайлы BrainTee (game layer):

| Тайл | Назначение |
|------|------------|
| 150 | Якорь базы |
| 152 / 153 | Верх / низ двери (одна колонка X) |
| 154 | Кнопка открытия двери (30 сек, только свои) |
| 155 | Слот для brainrot'а |
| 156 | Продажа (70% от cost) |
| 157 | Rich hook — нужны деньги, чтобы затащить сюда |
| 160 | Обычный spawner (каждые ~6 сек) |
| 161 | Hard spawner (редкий пул + broadcast) |
| 162 | Admin spawner (только rcon) |

Карта в репозитории: ~2210×110 тайлов, 17 баз, двери и spawner'ы.

---

## Общее по проекту

### Стек

- **C++** — форк DDNet 20.x
- **CMake + Ninja** — сборка
- **JSON** — определения brainrot'ов и сохранение аккаунтов

### Основные модули (`src/game/server/braintee/`)

| Модуль | Роль |
|--------|------|
| `braintee_manager` | Центральная логика: спавн, тик, экономика |
| `braintee_registry` | Загрузка `braintees.json` |
| `braintee_account` | Регистрация, логин, баланс, команды, persistence |
| `braintee_base` | Базы с карты, двери, switch'и, слоты |
| `braintee_entity` | Brainrot как entity в мире (virtual client id для snap) |
| `braintee_mount` | Перенос brainrot'а на голове игрока |
| `braintee_spawner` | Точки спавна с карты |

Интеграция в `gamecontext.cpp`, `gamecontroller.cpp`, `ddnet.cpp` (score → баланс аккаунта).

### Зависимости

Папка **`ddnet-libs/`** — бинарные библиотеки для Windows (curl, ffmpeg, sdl, …). Нужна для сборки без системных dev-пакетов.

### Известные проблемы

- Краш сервера при входе игрока — в отладке (см. логи `braintee-dbg`).
- Логин / duplicate session — в TODO.
- ID brainrot'ов — строковые, нужен переход на `0`, `1`, `2`.

---

## База на DDNet

Проект основан на [DDNet](https://ddnet.org). Подробная документация upstream: [docs/BUILDING.md](docs/BUILDING.md).
