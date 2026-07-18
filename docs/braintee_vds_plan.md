# BrainTee VDS plan

## Build folders

Windows build:

```bat
build_server_msvc.bat
```

Output folder: `build-msvc`.

Ubuntu 26.04 LTS build:

```sh
sudo apt update
sudo apt install -y build-essential cmake ninja-build git rustc cargo pkg-config python3 libmariadb-dev-compat
chmod +x build_server_ubuntu.sh start_server_ubuntu.sh
./build_server_ubuntu.sh
./start_server_ubuntu.sh
```

Output folder: `build-ubuntu`.

## Shared accounts for 2+ servers

Do not expose SQLite over the network. SQLite is a local file database and is not suitable for two game servers writing to the same remote file.

Use one central MariaDB/MySQL server instead:

- `server_1` and `server_2` both connect to the same MariaDB host.
- BrainTee accounts, inventory, rubles, bases, roles and active sessions live in SQL tables.
- Login uses an atomic session claim in the database, so the same account cannot be active on two servers at once.
- On disconnect, the server clears the account session.
- A heartbeat updates every 10-30 seconds, so dead/crashed servers release sessions automatically after a timeout.

Recommended session fields:

```sql
active_server_id VARCHAR(64) NULL,
active_client_id INT NULL,
session_token VARCHAR(64) NULL,
session_updated_at TIMESTAMP NULL
```

Login rule:

```sql
UPDATE braintee_accounts
SET active_server_id = ?, active_client_id = ?, session_token = ?, session_updated_at = NOW()
WHERE login = ?
  AND password_hash = ?
  AND (
    active_server_id IS NULL
    OR session_updated_at < NOW() - INTERVAL 60 SECOND
  );
```

If affected rows is `1`, login is accepted. If affected rows is `0`, the account is already online or the password is wrong.

## Network ports

Game servers need their DDNet UDP ports open, for example:

```sh
sudo ufw allow 8303/udp
sudo ufw allow 8304/udp
```

MariaDB should not be open to the whole internet. Prefer a private VDS network or WireGuard between machines.

If MariaDB must listen on a network address, allow only the game server IPs:

```sh
sudo ufw allow from GAME_SERVER_IP to any port 3306 proto tcp
```

## Next implementation step

Migrate `braintee_accounts.json` to SQL in stages:

1. Add SQL schema and migration/export tool.
2. Add SQL account backend behind `CBrainTeeAccountManager`.
3. Add central session locking/heartbeat.
4. Keep JSON as fallback for local Windows testing.
