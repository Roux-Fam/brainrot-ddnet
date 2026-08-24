# StealTee server module

The StealTee game mode is organized by responsibility instead of keeping every
file in one flat `braintee` directory.

```text
stealtee/
├── accounts/   account state, authentication, persistence and sessions
├── core/       definitions, registry, rarity, weights and the mode coordinator
├── gameplay/   world entities, bases, mounts, roulette, spawning and map tiles
├── services/   anti-bot coordination and Discord delivery
└── ui/         lobby projection and vote-menu presentation
```

## Dependency direction

- `core` defines the domain model and coordinates the mode.
- `accounts` depends only on core domain types and engine interfaces.
- `gameplay` may use core and accounts, but must not depend on UI.
- `services` integrate the mode with external systems and are owned by
  `CGameContext`.
- `ui` may query core/accounts, but gameplay must not include UI headers.

Use absolute module includes such as
`<game/server/stealtee/gameplay/entity.h>`. Do not add umbrella includes or
restore the old `game/server/braintee` paths.

## Compatibility boundary

Internal C++ types and files use `StealTee`. The following lower-case names are
kept intentionally until a deployment migration is available:

- `sv_braintee_*` configuration keys;
- `braintee_*` RCON/ECON commands;
- existing `braintee_accounts*.sqlite3` databases and runtime state files;
- the legacy JSON key `braintees`, accepted as a fallback.

New definition files should use `data/stealtee/stealtees.json` and the
`stealtees` array.

## Spawn tiers

Every Tee definition has an explicit `spawn_tier`. The three pools do not mix:

- tile `160` spawns tier 1 regular Tees;
- tile `241` spawns tier 2 valuable Tees;
- tile `242` spawns tier 3 top Tees.

Definitions also provide `experience_per_second`. Purchased Tees generate that
XP for their online owner once per second; mutation multipliers apply to XP as
well as money. XP is persisted in the shared account value store.

The bundled catalog now contains only Tee characters. The former brainrot
character catalog is no longer part of the game data.

## Audit notes

Resolved during the structural refactor:

- ECON no longer logs command arguments that can contain passwords or PINs.
- definition loading accepts safe configurable paths below `stealtee/` and the
  legacy `braintee/` directory instead of one hard-coded filename;
- source paths, type names, header guards and the client farm indicator now use
  consistent StealTee terminology;
- CMake source lists and data synchronization follow the new structure.

Follow-up work that should be behavioral, not mixed into file moves:

- split the large coordinator, account store, anti-bot and vote-menu sources
  behind smaller interfaces;
- tune anti-bot thresholds using captured metrics before changing ban behavior;
- migrate legacy console/config/database names with aliases and a documented
  rollback path;
- remove production passwords from tracked server configuration and rotate
  credentials already present in repository history.
