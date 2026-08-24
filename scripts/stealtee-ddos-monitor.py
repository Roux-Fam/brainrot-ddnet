#!/usr/bin/env python3

import json
import os
import sqlite3
import threading
import time
import sys
import urllib.error
import urllib.request
from collections import deque
from dataclasses import dataclass, field
from datetime import datetime, timezone

sys.path.insert(0, "/usr/local/lib")
try:
	import stealtee_ddos_stats as ddstats
except ImportError:
	# Keep existing installations working during the module-name migration.
	import braintee_ddos_stats as ddstats


def env_int(name, default):
	try:
		return int(os.environ.get(name, default))
	except ValueError:
		return default


def env_float(name, default):
	try:
		return float(os.environ.get(name, default))
	except ValueError:
		return default


WEBHOOK_URL = os.environ.get("DDOS_MONITOR_WEBHOOK_URL", "")
INTERFACE = os.environ.get("DDOS_MONITOR_INTERFACE", "net0")
SERVER_NAME = os.environ.get("DDOS_MONITOR_SERVER_NAME", "StealTee VPS")
SERVER_IP = os.environ.get("DDOS_MONITOR_SERVER_IP", "unknown")
DATABASE_PATH = os.environ.get(
	"DDOS_MONITOR_DATABASE", "/var/lib/braintee-ddos-monitor/monitor.sqlite3"
)
SAMPLE_SECONDS = max(0.25, env_float("DDOS_MONITOR_SAMPLE_SECONDS", 1.0))
START_PPS = max(1, env_int("DDOS_MONITOR_START_PPS", 8000))
HARD_START_PPS = max(START_PPS, env_int("DDOS_MONITOR_HARD_START_PPS", 30000))
START_SAMPLES = max(1, env_int("DDOS_MONITOR_START_SAMPLES", 2))
END_PPS = max(0, env_int("DDOS_MONITOR_END_PPS", 3000))
END_SECONDS = max(1, env_int("DDOS_MONITOR_END_SECONDS", 10))
UPDATE_SECONDS = max(15, env_int("DDOS_MONITOR_UPDATE_SECONDS", 30))
HISTORY_DAYS = max(1, env_int("DDOS_MONITOR_HISTORY_DAYS", 90))
SEND_STARTUP = env_int("DDOS_MONITOR_SEND_STARTUP", 1) != 0


def log(message):
	timestamp = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
	print(f"{timestamp} {message}", flush=True)


def format_number(value):
	return f"{int(round(value)):,}".replace(",", " ")


def format_duration(seconds):
	seconds = max(0, int(round(seconds)))
	hours, seconds = divmod(seconds, 3600)
	minutes, seconds = divmod(seconds, 60)
	if hours:
		return f"{hours} ч {minutes:02d} мин {seconds:02d} сек"
	if minutes:
		return f"{minutes} мин {seconds:02d} сек"
	return f"{seconds} сек"


def format_bytes(value):
	value = float(max(0, value))
	for suffix in ("Б", "КБ", "МБ", "ГБ", "ТБ"):
		if value < 1024.0 or suffix == "ТБ":
			return f"{value:.1f} {suffix}"
		value /= 1024.0
	return f"{value:.1f} ТБ"


def iso_timestamp(timestamp=None):
	if timestamp is None:
		timestamp = time.time()
	return datetime.fromtimestamp(timestamp, timezone.utc).isoformat().replace("+00:00", "Z")


def connect_database():
	connection = sqlite3.connect(DATABASE_PATH, timeout=5, isolation_level=None)
	connection.execute("PRAGMA busy_timeout=5000")
	return connection


def initialize_database():
	os.makedirs(os.path.dirname(DATABASE_PATH), mode=0o700, exist_ok=True)
	connection = connect_database()
	connection.execute("PRAGMA journal_mode=WAL")
	connection.execute("PRAGMA synchronous=NORMAL")
	connection.executescript(
		"""
		CREATE TABLE IF NOT EXISTS outbox (
			id INTEGER PRIMARY KEY AUTOINCREMENT,
			created_at INTEGER NOT NULL,
			payload TEXT NOT NULL,
			attempts INTEGER NOT NULL DEFAULT 0,
			next_try INTEGER NOT NULL DEFAULT 0
		);
		CREATE TABLE IF NOT EXISTS events (
			id INTEGER PRIMARY KEY AUTOINCREMENT,
			started_at INTEGER NOT NULL,
			ended_at INTEGER,
			status TEXT NOT NULL,
			peak_pps REAL NOT NULL DEFAULT 0,
			peak_mbps REAL NOT NULL DEFAULT 0,
			total_packets INTEGER NOT NULL DEFAULT 0,
			total_bytes INTEGER NOT NULL DEFAULT 0,
			ip_discards INTEGER NOT NULL DEFAULT 0,
			udp_noports INTEGER NOT NULL DEFAULT 0,
			udp_rcvbuf_errors INTEGER NOT NULL DEFAULT 0
		);
		CREATE TABLE IF NOT EXISTS minute_stats (
			timestamp INTEGER PRIMARY KEY,
			seconds REAL NOT NULL,
			avg_pps REAL NOT NULL,
			peak_pps REAL NOT NULL,
			avg_mbps REAL NOT NULL,
			total_packets INTEGER NOT NULL,
			total_bytes INTEGER NOT NULL,
			ip_discards INTEGER NOT NULL,
			udp_noports INTEGER NOT NULL,
			udp_rcvbuf_errors INTEGER NOT NULL
		);
		CREATE TABLE IF NOT EXISTS metadata (
			key TEXT PRIMARY KEY,
			value TEXT NOT NULL
		);
		CREATE INDEX IF NOT EXISTS idx_outbox_next_try ON outbox(next_try, id);
		CREATE INDEX IF NOT EXISTS idx_events_started_at ON events(started_at);
		"""
	)
	event_columns = {row[1] for row in connection.execute("PRAGMA table_info(events)")}
	for name, definition in {
		"firewall_dropped": "INTEGER NOT NULL DEFAULT 0",
		"firewall_bytes": "INTEGER NOT NULL DEFAULT 0",
		"game_invalid": "INTEGER NOT NULL DEFAULT 0",
		"ssh_ack": "INTEGER NOT NULL DEFAULT 0",
		"ssh_syn": "INTEGER NOT NULL DEFAULT 0",
		"ntp_reflection": "INTEGER NOT NULL DEFAULT 0",
		"bogon": "INTEGER NOT NULL DEFAULT 0",
		"attack_type": "TEXT NOT NULL DEFAULT ''",
	}.items():
		if name not in event_columns:
			connection.execute(f"ALTER TABLE events ADD COLUMN {name} {definition}")
	connection.execute(
		"""
		UPDATE events
		SET ended_at=COALESCE(ended_at, ?), status='monitor_restarted'
		WHERE status='active'
		""",
		(int(time.time()),),
	)
	connection.close()


def enqueue_payload(payload):
	connection = connect_database()
	connection.execute(
		"INSERT INTO outbox(created_at, payload, next_try) VALUES(?, ?, ?)",
		(int(time.time()), json.dumps(payload, ensure_ascii=False), int(time.time())),
	)
	connection.close()


def get_metadata(key):
	connection = connect_database()
	row = connection.execute("SELECT value FROM metadata WHERE key=?", (key,)).fetchone()
	connection.close()
	return row[0] if row else None


def set_metadata(key, value):
	connection = connect_database()
	connection.execute(
		"""
		INSERT INTO metadata(key, value) VALUES(?, ?)
		ON CONFLICT(key) DO UPDATE SET value=excluded.value
		""",
		(key, str(value)),
	)
	connection.close()


class WebhookWorker(threading.Thread):
	def __init__(self, stop_event):
		super().__init__(name="discord-webhook", daemon=True)
		self.stop_event = stop_event

	def run(self):
		while not self.stop_event.is_set():
			if not self.send_next():
				self.stop_event.wait(1.0)

	def send_next(self):
		connection = connect_database()
		row = connection.execute(
			"""
			SELECT id, payload, attempts
			FROM outbox
			WHERE next_try<=?
			ORDER BY id
			LIMIT 1
			""",
			(int(time.time()),),
		).fetchone()
		connection.close()
		if not row:
			return False

		message_id, payload, attempts = row
		retry_after = min(300, max(5, 2 ** min(attempts, 8)))
		try:
			request = urllib.request.Request(
				WEBHOOK_URL,
				data=payload.encode("utf-8"),
				headers={
					"Content-Type": "application/json",
					"User-Agent": "StealTee-DDoS-Monitor/1.0",
				},
				method="POST",
			)
			with urllib.request.urlopen(request, timeout=8) as response:
				if 200 <= response.status < 300:
					connection = connect_database()
					connection.execute("DELETE FROM outbox WHERE id=?", (message_id,))
					connection.close()
					return True
		except urllib.error.HTTPError as error:
			if error.code == 429:
				try:
					body = json.loads(error.read().decode("utf-8"))
					retry_after = max(1, int(float(body.get("retry_after", 1)) + 1))
				except (ValueError, json.JSONDecodeError):
					retry_after = 5
			log(f"Discord webhook HTTP error {error.code}; retry in {retry_after}s")
		except (OSError, urllib.error.URLError) as error:
			log(f"Discord webhook unavailable; retry in {retry_after}s: {error}")

		connection = connect_database()
		connection.execute(
			"UPDATE outbox SET attempts=attempts+1, next_try=? WHERE id=?",
			(int(time.time()) + retry_after, message_id),
		)
		connection.close()
		return True


def make_payload(title, color, description, fields):
	return {
		"username": "StealTee DDoS Monitor",
		"allowed_mentions": {"parse": []},
		"embeds": [
			{
				"title": title,
				"description": description,
				"color": color,
				"timestamp": iso_timestamp(),
				"fields": [
					{"name": name, "value": str(value), "inline": inline}
					for name, value, inline in fields
				],
				"footer": {"text": f"{SERVER_NAME} | {SERVER_IP}"},
			}
		],
	}


def read_interface_counters():
	base = f"/sys/class/net/{INTERFACE}/statistics"
	return {
		"packets": int(open(f"{base}/rx_packets", encoding="ascii").read()),
		"bytes": int(open(f"{base}/rx_bytes", encoding="ascii").read()),
	}


def read_antiddos_counters():
	shared = ddstats.read_shared_stats(max_age=5.0)
	return shared.get("nft", {}) if shared else {}


def read_snmp_counters():
	lines = open("/proc/net/snmp", encoding="ascii").read().splitlines()
	sections = {}
	for index in range(0, len(lines), 2):
		header = lines[index].split()
		values = lines[index + 1].split()
		if header and values and header[0] == values[0]:
			sections[header[0][:-1]] = {
				name: int(value) for name, value in zip(header[1:], values[1:])
			}
	return {
		"ip_discards": sections.get("Ip", {}).get("InDiscards", 0),
		"udp_noports": sections.get("Udp", {}).get("NoPorts", 0),
		"udp_rcvbuf_errors": sections.get("Udp", {}).get("RcvbufErrors", 0),
	}


@dataclass
class Sample:
	timestamp: float
	duration: float
	packets: int
	bytes: int
	pps: float
	mbps: float
	ip_discards: int
	udp_noports: int
	udp_rcvbuf_errors: int
	firewall_dropped: int = 0
	firewall_bytes: int = 0
	game_invalid: int = 0
	ssh_ack: int = 0
	ssh_syn: int = 0
	ntp_reflection: int = 0
	bogon: int = 0
	blocked_by: dict = field(default_factory=dict)

	@property
	def average_packet_size(self):
		return self.bytes / self.packets if self.packets else 0


@dataclass
class Attack:
	started_at: float
	event_id: int
	total_packets: int = 0
	total_bytes: int = 0
	total_seconds: float = 0
	peak_pps: float = 0
	peak_mbps: float = 0
	ip_discards: int = 0
	udp_noports: int = 0
	udp_rcvbuf_errors: int = 0
	firewall_dropped: int = 0
	firewall_bytes: int = 0
	game_invalid: int = 0
	ssh_ack: int = 0
	ssh_syn: int = 0
	ntp_reflection: int = 0
	bogon: int = 0
	blocked_by: dict = field(default_factory=dict)

	def add(self, sample):
		self.total_packets += sample.packets
		self.total_bytes += sample.bytes
		self.total_seconds += sample.duration
		self.peak_pps = max(self.peak_pps, sample.pps)
		self.peak_mbps = max(self.peak_mbps, sample.mbps)
		self.ip_discards += sample.ip_discards
		self.udp_noports += sample.udp_noports
		self.udp_rcvbuf_errors += sample.udp_rcvbuf_errors
		self.firewall_dropped += sample.firewall_dropped
		self.firewall_bytes += sample.firewall_bytes
		self.game_invalid += sample.game_invalid
		self.ssh_ack += sample.ssh_ack
		self.ssh_syn += sample.ssh_syn
		self.ntp_reflection += sample.ntp_reflection
		self.bogon += sample.bogon
		ddstats.merge_named(self.blocked_by, sample.blocked_by)

	@property
	def average_pps(self):
		return self.total_packets / self.total_seconds if self.total_seconds else 0

	@property
	def average_packet_size(self):
		return self.total_bytes / self.total_packets if self.total_packets else 0

	@property
	def classification(self):
		return ddstats.classify_attack({
			"packets": self.total_packets,
			"bytes": self.total_bytes,
			"game_invalid_packets": self.game_invalid,
			"ssh_ack_packets": self.ssh_ack,
			"ssh_syn_packets": self.ssh_syn,
			"reflection_packets": self.ntp_reflection,
			"consequence_buffer_errors": self.udp_rcvbuf_errors,
			"blocked_by": self.blocked_by,
		})

	@property
	def filtering_reason(self):
		return ddstats.filtering_reason({"blocked_by": self.blocked_by})


class MinuteAccumulator:
	def __init__(self):
		self.timestamp = None
		self.reset()

	def reset(self):
		self.seconds = 0.0
		self.packets = 0
		self.bytes = 0
		self.peak_pps = 0.0
		self.ip_discards = 0
		self.udp_noports = 0
		self.udp_rcvbuf_errors = 0

	def add(self, sample):
		minute = int(sample.timestamp // 60) * 60
		if self.timestamp is None:
			self.timestamp = minute
		elif minute != self.timestamp:
			self.flush()
			self.timestamp = minute
			self.reset()
		self.seconds += sample.duration
		self.packets += sample.packets
		self.bytes += sample.bytes
		self.peak_pps = max(self.peak_pps, sample.pps)
		self.ip_discards += sample.ip_discards
		self.udp_noports += sample.udp_noports
		self.udp_rcvbuf_errors += sample.udp_rcvbuf_errors

	def flush(self):
		if self.timestamp is None or self.seconds <= 0:
			return
		connection = connect_database()
		connection.execute(
			"""
			INSERT OR REPLACE INTO minute_stats(
				timestamp, seconds, avg_pps, peak_pps, avg_mbps,
				total_packets, total_bytes, ip_discards, udp_noports,
				udp_rcvbuf_errors
			) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
			""",
			(
				self.timestamp,
				self.seconds,
				self.packets / self.seconds,
				self.peak_pps,
				self.bytes * 8 / self.seconds / 1_000_000,
				self.packets,
				self.bytes,
				self.ip_discards,
				self.udp_noports,
				self.udp_rcvbuf_errors,
			),
		)
		connection.close()


def start_event(started_at):
	connection = connect_database()
	cursor = connection.execute(
		"INSERT INTO events(started_at, status) VALUES(?, 'active')",
		(int(started_at),),
	)
	event_id = cursor.lastrowid
	connection.close()
	return event_id


def save_event(attack, status, ended_at=None):
	connection = connect_database()
	connection.execute(
		"""
		UPDATE events
		SET ended_at=?, status=?, peak_pps=?, peak_mbps=?,
			total_packets=?, total_bytes=?, ip_discards=?,
			udp_noports=?, udp_rcvbuf_errors=?, firewall_dropped=?,
			firewall_bytes=?, game_invalid=?, ssh_ack=?, ssh_syn=?,
			ntp_reflection=?, bogon=?, attack_type=?
		WHERE id=?
		""",
		(
			int(ended_at) if ended_at else None, status,
			attack.peak_pps, attack.peak_mbps, attack.total_packets,
			attack.total_bytes, attack.ip_discards, attack.udp_noports,
			attack.udp_rcvbuf_errors, attack.firewall_dropped,
			attack.firewall_bytes, attack.game_invalid, attack.ssh_ack,
			attack.ssh_syn, attack.ntp_reflection, attack.bogon,
			attack.classification, attack.event_id,
		),
	)
	connection.close()


def recent_baseline():
	connection = connect_database()
	row = connection.execute(
		"""
		SELECT COALESCE(AVG(avg_pps), 0), COALESCE(MAX(peak_pps), 0)
		FROM minute_stats
		WHERE timestamp>=?
		""",
		(int(time.time()) - 600,),
	).fetchone()
	connection.close()
	return row


def previous_event(event_id):
	connection = connect_database()
	row = connection.execute(
		"""
		SELECT peak_pps, total_packets
		FROM events
		WHERE id<>? AND status='finished'
		ORDER BY started_at DESC
		LIMIT 1
		""",
		(event_id,),
	).fetchone()
	connection.close()
	return row


def antiddos_field(attack):
	passed = max(0, attack.total_packets - attack.firewall_dropped)
	return (
		f"Отброшено: {format_number(attack.firewall_dropped)}\n"
		f"Не прошли DDNet-проверку: {format_number(attack.game_invalid)}\n"
		f"SSH ACK/SYN: {format_number(attack.ssh_ack)} / {format_number(attack.ssh_syn)}\n"
		f"NTP reflection: {format_number(attack.ntp_reflection)}\n"
		f"Не отброшено firewall (оценка): {format_number(passed)}"
	)


def attack_fields(attack, sample):
	return [
		("Тип атаки", attack.classification, False),
		("Сработавшие правила", attack.filtering_reason, False),
		("Текущий PPS", format_number(sample.pps), True),
		("Пиковый PPS", format_number(attack.peak_pps), True),
		("Трафик", f"{sample.mbps:.1f} Мбит/с", True),
		("Получено пакетов", format_number(attack.total_packets), True),
		("Средний размер", f"{attack.average_packet_size:.0f} байт", True),
		("Длительность", format_duration(attack.total_seconds), True),
		("Анти-DDoS", antiddos_field(attack), False),
		(
			"Потери ядра",
			f"IP discard: {format_number(attack.ip_discards)}\n"
			f"UDP buffer: {format_number(attack.udp_rcvbuf_errors)}",
			False,
		),
	]


def queue_start_message(attack, sample):
	baseline_avg, baseline_peak = recent_baseline()
	fields = attack_fields(attack, sample)
	fields.append(
		(
			"Фон до атаки",
			f"Средний: {format_number(baseline_avg)} PPS\n"
			f"Пик за 10 минут: {format_number(baseline_peak)} PPS",
			False,
		)
	)
	enqueue_payload(
		make_payload(
			"DDoS: атака обнаружена",
			0xE74C3C,
			"Зафиксирован резкий рост количества входящих пакетов.",
			fields,
		)
	)


def queue_update_message(attack, sample):
	enqueue_payload(
		make_payload(
			"DDoS: атака продолжается",
			0xF39C12,
			"Текущая статистика активной сетевой атаки.",
			attack_fields(attack, sample),
		)
	)


def queue_end_message(attack, sample):
	fields = [
		("Тип атаки", attack.classification, False),
		("Сработавшие правила", attack.filtering_reason, False),
		("Длительность", format_duration(attack.total_seconds), True),
		("Пиковый PPS", format_number(attack.peak_pps), True),
		("Средний PPS", format_number(attack.average_pps), True),
		("Всего пакетов", format_number(attack.total_packets), True),
		("Объём", format_bytes(attack.total_bytes), True),
		("Средний размер", f"{attack.average_packet_size:.0f} байт", True),
		("Анти-DDoS", antiddos_field(attack), False),
		(
			"Потери",
			f"IP discard: {format_number(attack.ip_discards)}\n"
			f"UDP no-port: {format_number(attack.udp_noports)}\n"
			f"UDP buffer: {format_number(attack.udp_rcvbuf_errors)}",
			False,
		),
	]
	previous = previous_event(attack.event_id)
	if previous:
		peak_change = (
			(attack.peak_pps - previous[0]) * 100 / previous[0] if previous[0] else 0
		)
		packet_change = (
			(attack.total_packets - previous[1]) * 100 / previous[1]
			if previous[1]
			else 0
		)
		fields.append(
			(
				"Сравнение с прошлой атакой",
				f"Пиковый PPS: {peak_change:+.1f}%\n"
				f"Количество пакетов: {packet_change:+.1f}%",
				False,
			)
		)
	enqueue_payload(
		make_payload(
			"DDoS: атака закончилась",
			0x2ECC71,
			"Поток вернулся ниже установленного порога.",
			fields,
		)
	)


def queue_startup_message():
	enqueue_payload(
		make_payload(
			"DDoS-монитор запущен",
			0x3498DB,
			"Пакетный монитор активен и сохраняет минутную историю.",
			[
				("Интерфейс", INTERFACE, True),
				("Порог атаки", f"{format_number(START_PPS)} PPS", True),
				("Мгновенный порог", f"{format_number(HARD_START_PPS)} PPS", True),
				("Порог завершения", f"{format_number(END_PPS)} PPS", True),
			],
		)
	)


def prune_history():
	cutoff = int(time.time()) - HISTORY_DAYS * 86400
	connection = connect_database()
	connection.execute("DELETE FROM minute_stats WHERE timestamp<?", (cutoff,))
	connection.execute("DELETE FROM events WHERE started_at<? AND status<>'active'", (cutoff,))
	connection.execute("DELETE FROM outbox WHERE created_at<?", (cutoff,))
	connection.execute("DELETE FROM outbox WHERE id NOT IN (SELECT id FROM outbox ORDER BY id DESC LIMIT 1000)")
	connection.execute("PRAGMA wal_checkpoint(PASSIVE)")
	connection.close()


def run_monitor():
	if not WEBHOOK_URL.startswith("https://discord.com/api/webhooks/"):
		raise SystemExit("DDOS_MONITOR_WEBHOOK_URL is missing or invalid")

	initialize_database()
	stop_event = threading.Event()
	worker = WebhookWorker(stop_event)
	worker.start()

	if SEND_STARTUP:
		last_notice = int(get_metadata("last_startup_notice") or 0)
		if time.time() - last_notice >= 3600:
			queue_startup_message()
			set_metadata("last_startup_notice", int(time.time()))

	previous_interface = read_interface_counters()
	previous_snmp = read_snmp_counters()
	previous_antiddos = read_antiddos_counters()
	previous_monotonic = time.monotonic()
	next_sample = previous_monotonic + SAMPLE_SECONDS
	recent_high = deque(maxlen=START_SAMPLES)
	attack = None
	recovery_seconds = 0.0
	last_update = 0.0
	start_pending = False
	minute = MinuteAccumulator()
	last_prune = 0.0

	log(
		f"monitoring {INTERFACE}: start={START_PPS}pps "
		f"hard={HARD_START_PPS}pps end={END_PPS}pps"
	)

	try:
		while True:
			sleep_seconds = next_sample - time.monotonic()
			if sleep_seconds > 0:
				time.sleep(sleep_seconds)
			now_monotonic = time.monotonic()
			now = time.time()
			current_interface = read_interface_counters()
			current_snmp = read_snmp_counters()
			current_antiddos = read_antiddos_counters()
			if not current_antiddos.get("read_ok"):
				current_antiddos = previous_antiddos
			antiddos_delta = ddstats.nft_deltas(current_antiddos, previous_antiddos)
			duration = max(0.001, now_monotonic - previous_monotonic)
			packets = max(0, current_interface["packets"] - previous_interface["packets"])
			byte_count = max(0, current_interface["bytes"] - previous_interface["bytes"])
			sample = Sample(
				timestamp=now,
				duration=duration,
				packets=packets,
				bytes=byte_count,
				pps=packets / duration,
				mbps=byte_count * 8 / duration / 1_000_000,
				ip_discards=max(
					0, current_snmp["ip_discards"] - previous_snmp["ip_discards"]
				),
				udp_noports=max(
					0, current_snmp["udp_noports"] - previous_snmp["udp_noports"]
				),
				udp_rcvbuf_errors=max(
					0,
					current_snmp["udp_rcvbuf_errors"]
					- previous_snmp["udp_rcvbuf_errors"],
				),
				firewall_dropped=antiddos_delta["total_packets"],
				firewall_bytes=antiddos_delta["total_bytes"],
				game_invalid=antiddos_delta["game_invalid_packets"],
				ssh_ack=antiddos_delta["ssh_ack_packets"],
				ssh_syn=antiddos_delta["ssh_syn_packets"],
				ntp_reflection=antiddos_delta["reflection_packets"],
				bogon=antiddos_delta["bogon_packets"],
				blocked_by=antiddos_delta["named"],
			)
			minute.add(sample)

			if attack is None:
				if sample.pps >= START_PPS:
					recent_high.append(sample)
				else:
					recent_high.clear()

				if sample.pps >= HARD_START_PPS or len(recent_high) >= START_SAMPLES:
					seed_samples = list(recent_high) or [sample]
					started_at = seed_samples[0].timestamp - seed_samples[0].duration
					attack = Attack(started_at, start_event(started_at))
					for seed_sample in seed_samples:
						attack.add(seed_sample)
					recovery_seconds = 0.0
					last_update = now
					save_event(attack, "active")
					# The shared nft snapshot can trail the interface sample by one second.
					# Delay the first webhook so it never reports a misleading zero drop.
					start_pending = True
					log(
						f"attack started: {sample.pps:.0f}pps "
						f"{sample.mbps:.1f}Mbps"
					)
					recent_high.clear()
			else:
				attack.add(sample)
				if start_pending:
					save_event(attack, "active")
					queue_start_message(attack, sample)
					start_pending = False
					last_update = now
				if sample.pps < END_PPS:
					recovery_seconds += duration
				else:
					recovery_seconds = 0.0

				if now - last_update >= UPDATE_SECONDS:
					save_event(attack, "active")
					queue_update_message(attack, sample)
					last_update = now

				if recovery_seconds >= END_SECONDS:
					save_event(attack, "finished", now)
					queue_end_message(attack, sample)
					log(
						f"attack ended: peak={attack.peak_pps:.0f}pps "
						f"packets={attack.total_packets}"
					)
					attack = None
					start_pending = False
					recovery_seconds = 0.0

			if now - last_prune >= 3600:
				prune_history()
				last_prune = now

			previous_interface = current_interface
			previous_snmp = current_snmp
			previous_antiddos = current_antiddos
			previous_monotonic = now_monotonic
			next_sample += SAMPLE_SECONDS
			if next_sample < now_monotonic:
				next_sample = now_monotonic + SAMPLE_SECONDS
	finally:
		minute.flush()
		if attack is not None:
			save_event(attack, "monitor_stopped", time.time())
		stop_event.set()
		worker.join(timeout=3)


if __name__ == "__main__":
	run_monitor()
