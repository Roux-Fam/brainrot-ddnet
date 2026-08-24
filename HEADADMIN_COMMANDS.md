# StealTee headadmin RCON commands

These custom commands are available to the persistent `headadmin` account role
and to a full RCON administrator. They are intentionally not available to the
`moderator` account role.

## Tee control

| Command | Purpose |
| --- | --- |
| `tee_spawn [x] [y]` | Spawn a random tier 1 Tee. Uses the caller position when coordinates are omitted. |
| `tee_spawn_id <tee_id> [x] [y]` | Spawn one exact Tee definition. |
| `tee_spawn_t3 [x] [y]` | Spawn a random tier 3 Tee. |
| `tee_spawn_tier <1-3> [x] [y]` | Spawn a random Tee from the selected tier. |
| `tee_clear` | Remove all loose, unowned Tees from the map. |
| `tee_reload` | Reload `stealtees.json` without restarting the server. |

## Accounts

`<login>` may also be an exact online player name where supported.

| Command | Purpose |
| --- | --- |
| `acc_info <login>` | Show account role, currencies, progress and base information. |
| `acc_money_add <login> <amount>` | Add or subtract account money. |
| `acc_money_set <login> <amount>` | Replace the account money value. |
| `acc_rub_add <login> <amount>` | Add or subtract DDubles. |
| `acc_rub_set <login> <amount>` | Replace the DDubles value. |
| `acc_xp_add <login> <amount>` | Add or subtract account experience. |
| `acc_token_add <login> <amount>` | Add enemy-door tokens. |
| `acc_set <login> <field> <value>` | Set `balance`, `rubles`, `xp`, `rebirths` or `tutorial_stage`. |
| `acc_base <client_id> <base_id>` | Assign a base to an online player. |
| `acc_unbase <login>` | Remove the account's current base and stored Tee slots. |
| `acc_tee_add <login> <tee_id> [mutation]` | Put a Tee into the account base; mutation is `none`, `fire`, `radiation` or `rainbow`. |
| `acc_vip <login> <days>` | Grant VIP for the specified number of days. |
| `acc_role <login> <none\|moderator\|headadmin>` | Set the persistent account RCON role. |
| `acc_mod <login>` | Shortcut that grants the moderator role. |
| `acc_pass <login> <new_password>` | Replace the password, invalidate sessions and disconnect the account. Arguments are excluded from history/logs. |
| `acc_pin <login> <4_digit_pin>` | Replace the immutable account PIN. Arguments are excluded from history/logs. |
| `acc_reset <login>` | Reset gameplay progress while keeping the account identity. |
| `acc_del <login>` | Permanently delete the account. This cannot be undone. |

## Roulette and server

| Command | Purpose |
| --- | --- |
| `roul_stat` | Show the active roulette round and wagers. |
| `roul_cancel` | Cancel the round and refund every wager. |
| `roul_force <0-36>` | Force the next roulette result once. |
| `srv_luck <multiplier> <minutes>` | Enable a temporary luck multiplier on this server. |
| `pstat [client_id]` | Show online IDs, IP addresses, accounts and client versions. |
| `jail <client_id> [hours] [reason]` | Jail a player and persist the punishment by IP. |
| `unjail <client_id>` | Release a jailed player. |
| `vanish` | Toggle safe invisible administration mode. |
| `heli_companion <client_id>` | Give a helicopter companion to a player. |
| `unheli_companion <client_id>` | Remove the helicopter companion. |
| `effect1` | Toggle Tee rainbow particles. |
| `effect2` | Toggle player rainbow particles. |
| `effect3` | Toggle global disco particles. |
| `server_alert <message>` | Send a prominent server alert. |
| `mod_alert <message>` | Send a moderator-styled alert. |
| `adminabuse_broadcast <message>` | Send the custom administration broadcast. |
| `kill_pl <client_id>` | Kill the selected player character. |

## Safety notes

- Use `acc_info` before destructive account operations.
- `acc_del`, `acc_reset`, `acc_unbase`, `acc_pass` and `acc_pin` affect persistent data.
- Passwords and PINs must never be pasted into chat; run those commands only through RCON/ECON.
- The removed custom BotGuard commands and `sv_braintee_antibot_*` settings no longer exist. DDNet's standard engine antibot remains unchanged.
