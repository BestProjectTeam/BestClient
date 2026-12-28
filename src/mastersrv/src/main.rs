use arc_swap::ArcSwap;
use arrayvec::ArrayString;
use arrayvec::ArrayVec;
use clap::value_t_or_exit;
use clap::App;
use clap::Arg;
use headers::HeaderMapExt as _;
use rand::random;
use serde::Deserialize;
use serde::Serialize;
use serde_json as json;
use sha2::Digest;
use sha2::Sha512_256 as SecureHash;
use std::borrow::Cow;
use std::collections::hash_map;
use std::collections::BTreeMap;
use std::collections::HashMap;
use std::ffi::OsStr;
use std::fmt;
use std::io;
use std::io::Write;
use std::mem;
use std::net::IpAddr;
use std::net::SocketAddr;
use std::panic;
use std::panic::UnwindSafe;
use std::path::Path;
use std::process;
use std::str;
use std::sync;
use std::sync::Arc;
use std::sync::Mutex;
use std::time::Duration;
use std::time::Instant;
use std::time::SystemTime;
use tokio::fs;
use tokio::fs::File;
use tokio::io::AsyncReadExt;
use tokio::time;
use warp::http::StatusCode;
use warp::Filter;

#[macro_use]
extern crate log;

use crate::addr::Addr;
use crate::addr::Protocol;
use crate::addr::RegisterAddr;
use crate::config::ConfigLocation;
use crate::config::{BanReason, Config};
use crate::locations::Location;
use crate::locations::Locations;

// Naming convention: Always use the abbreviation `addr` except in user-facing
// (e.g. serialized) identifiers.
mod addr;
mod community_token;
mod config;
mod locations;

const SERVER_TIMEOUT_SECONDS: i64 = 30;

type ShortString = ArrayString<[u8; 64]>;

#[derive(Debug, Deserialize)]
struct Register {
    address: RegisterAddr,
    secret: ShortString,
    connless_request_token: Option<ShortString>,
    challenge_secret: ShortString,
    challenge_token: Option<ShortString>,
    community_token: Option<ShortString>,
    info_serial: i64,
    info: Option<json::Value>,
}

#[derive(Debug, Deserialize)]
struct Delete {
    address: RegisterAddr,
    secret: ShortString,
}

#[derive(Debug, Serialize)]
#[serde(rename_all = "snake_case", tag = "status")]
enum RegisterResponse {
    Success,
    NeedChallenge,
    NeedInfo,
    Error(RegisterError),
}

#[derive(Debug, Serialize)]
struct RegisterError {
    #[serde(skip)]
    status: StatusCode,
    message: Cow<'static, str>,
}

impl RegisterError {
    fn new(s: String) -> RegisterError {
        RegisterError {
            status: StatusCode::BAD_REQUEST,
            message: Cow::Owned(s),
        }
    }
    fn banned(reason: Option<&str>) -> RegisterError {
        RegisterError {
            status: StatusCode::FORBIDDEN,
            message: if let Some(reason) = reason {
                Cow::Owned(format!("banned: {reason}"))
            } else {
                Cow::Borrowed("banned")
            },
        }
    }
    fn unsupported_media_type() -> RegisterError {
        RegisterError {
            status: StatusCode::UNSUPPORTED_MEDIA_TYPE,
            message: Cow::Borrowed("The request's Content-Type is not supported"),
        }
    }
    fn internal(message: &'static str) -> RegisterError {
        RegisterError {
            status: StatusCode::INTERNAL_SERVER_ERROR,
            message: Cow::Borrowed(message),
        }
    }
    fn status(&self) -> StatusCode {
        self.status
    }
}

impl From<&'static str> for RegisterError {
    fn from(s: &'static str) -> RegisterError {
        RegisterError {
            status: StatusCode::BAD_REQUEST,
            message: Cow::Borrowed(s),
        }
    }
}

/// Time in milliseconds since the epoch of the timekeeper.
#[derive(Clone, Copy, Debug, Deserialize, Eq, Ord, PartialEq, PartialOrd, Serialize)]
struct Timestamp(i64);

impl Timestamp {
    fn minus_seconds(self, seconds: i64) -> Timestamp {
        Timestamp(self.0.saturating_sub(seconds.saturating_mul(1_000)))
    }
    fn difference_added(self, other: Timestamp, base: Timestamp) -> Option<Timestamp> {
        let millis = i128::from(self.0) + i128::from(other.0) - i128::from(base.0);
        i64::try_from(millis).ok().map(Timestamp)
    }
}

#[derive(Clone, Copy)]
struct Timekeeper {
    instant: Instant,
    system: SystemTime,
}

impl Timekeeper {
    fn new() -> Timekeeper {
        Timekeeper {
            instant: Instant::now(),
            system: SystemTime::now(),
        }
    }
    fn now(&self) -> Timestamp {
        Timestamp(i64::try_from(self.instant.elapsed().as_millis()).unwrap_or(i64::MAX))
    }
    fn translate_system_time(&self, system: SystemTime) -> Timestamp {
        let difference = match system.duration_since(self.system) {
            Ok(d) => i64::try_from(d.as_millis()).unwrap_or(i64::MAX),
            Err(e) => i64::try_from(e.duration().as_millis()).map_or(i64::MIN, |millis| -millis),
        };
        Timestamp(difference)
    }
}

#[derive(Debug, Serialize)]
struct SerializedServers<'a> {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub communities: Option<&'a json::value::RawValue>,
    pub servers: Vec<SerializedServer<'a>>,
}

impl<'a> SerializedServers<'a> {
    fn new(communities: Option<&'a json::value::RawValue>) -> SerializedServers<'a> {
        SerializedServers {
            communities,
            servers: Vec::new(),
        }
    }
}

#[derive(Debug, Serialize)]
struct SerializedServer<'a> {
    pub addresses: &'a [Addr],
    #[serde(skip_serializing_if = "Option::is_none")]
    pub community: Option<ShortString>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub location: Option<Location>,
    pub info: &'a json::value::RawValue,
}

impl<'a> SerializedServer<'a> {
    fn new(server: &'a Server, location: Option<Location>) -> SerializedServer<'a> {
        SerializedServer {
            addresses: &server.addresses,
            community: server.community,
            location,
            info: &server.info,
        }
    }
}

#[derive(Deserialize, Serialize)]
struct DumpServer<'a> {
    pub info_serial: i64,
    pub info: Cow<'a, json::value::RawValue>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub community: Option<ShortString>,
}

impl<'a> From<&'a Server> for DumpServer<'a> {
    fn from(server: &'a Server) -> DumpServer<'a> {
        DumpServer {
            info_serial: server.info_serial,
            info: Cow::Borrowed(&server.info),
            community: server.community,
        }
    }
}

#[derive(Deserialize, Serialize)]
struct Dump<'a> {
    pub now: Timestamp,
    // Use `BTreeMap`s so the serialization is stable.
    pub addresses: BTreeMap<Addr, AddrInfo>,
    pub servers: BTreeMap<ShortString, DumpServer<'a>>,
}

impl<'a> Dump<'a> {
    fn new(now: Timestamp, servers: &'a Servers) -> Dump<'a> {
        Dump {
            now,
            addresses: servers
                .addresses
                .iter()
                .map(|(&addr, a_info)| (addr, a_info.clone()))
                .collect(),
            servers: servers
                .servers
                .iter()
                .map(|(&secret, server)| (secret, DumpServer::from(server)))
                .collect(),
        }
    }
    fn fixup_timestamps(&mut self, new_now: Timestamp) -> io::Result<()> {
        let self_now = self.now;
        let translate_timestamp = |ts| {
            new_now.difference_added(ts, self_now).ok_or_else(|| {
                io::Error::new(io::ErrorKind::InvalidData, "dump timestamp overflow")
            })
        };
        self.now = translate_timestamp(self.now)?;
        for a_info in self.addresses.values_mut() {
            a_info.ping_time = translate_timestamp(a_info.ping_time)?;
        }
        Ok(())
    }
}

#[derive(Clone, Copy, Deserialize, Eq, Ord, PartialEq, PartialOrd, Serialize)]
#[serde(rename_all = "snake_case")]
enum EntryKind {
    Backcompat,
    Mastersrv,
}

#[derive(Clone, Deserialize, Serialize)]
struct AddrInfo {
    kind: EntryKind,
    ping_time: Timestamp,
    #[serde(skip_serializing_if = "Option::is_none")]
    location: Option<Location>,
    secret: ShortString,
}

struct Challenge {
    current: ShortString,
    prev: ShortString,
}

impl Challenge {
    fn is_valid(&self, challenge: &str) -> bool {
        challenge == &self.current || challenge == &self.prev
    }
    fn current(&self) -> &str {
        &self.current
    }
}

struct Challenger {
    seed: [u8; 16],
    prev_seed: [u8; 16],
}

impl Challenger {
    fn new() -> Challenger {
        Challenger {
            seed: random(),
            prev_seed: random(),
        }
    }
    fn reseed(&mut self) {
        self.prev_seed = mem::replace(&mut self.seed, random());
    }
    fn for_addr(&self, addr: &Addr) -> Option<Challenge> {
        fn hash(seed: &[u8], addr: &[u8]) -> Option<ShortString> {
            let mut hash = SecureHash::new();
            hash.update(addr);
            hash.update(seed);
            let mut buf = [0; 64];
            let len =
                base64::encode_config_slice(&hash.finalize()[..16], base64::STANDARD, &mut buf);
            ShortString::from(str::from_utf8(&buf[..len]).ok()?).ok()
        }
        let mut buf: ArrayVec<[u8; 128]> = ArrayVec::new();
        write!(&mut buf, "{addr}").ok()?;
        Some(Challenge {
            current: hash(&self.seed, &buf)?,
            prev: hash(&self.prev_seed, &buf)?,
        })
    }
}

struct Shared<'a> {
    challenger: &'a Mutex<Challenger>,
    config: &'a Config,
    servers: &'a Mutex<Servers>,
    socket: &'a Arc<tokio::net::UdpSocket>,
    timekeeper: Timekeeper,
}

impl<'a> Shared<'a> {
    fn challenge_for_addr(&self, addr: &Addr) -> Result<Challenge, RegisterError> {
        self.challenger
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner)
            .for_addr(addr)
            .ok_or_else(|| RegisterError::internal("could not generate challenge"))
    }
    fn lock_servers(&'a self) -> sync::MutexGuard<'a, Servers> {
        self.servers
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner)
    }
}

/// Maintains a mapping from server addresses to server info.
///
/// Also maintains a mapping from addresses to corresponding server addresses.
#[derive(Clone)]
struct Servers {
    pub addresses: HashMap<Addr, AddrInfo>,
    pub servers: HashMap<ShortString, Server>,
}

enum AddResult {
    Added,
    Refreshed,
    NeedInfo,
    Obsolete,
    Inconsistent,
}

enum RemoveResult {
    Removed,
    NotFound,
    Inconsistent,
}

struct FromDumpError;

impl Servers {
    fn new() -> Servers {
        Servers {
            addresses: HashMap::new(),
            servers: HashMap::new(),
        }
    }
    fn add(
        &mut self,
        addr: Addr,
        a_info: AddrInfo,
        info_serial: i64,
        info: Option<Cow<'_, json::value::RawValue>>,
        community: Option<&ShortString>,
    ) -> AddResult {
        let secret = a_info.secret;
        let need_info = self
            .servers
            .get(&secret)
            .is_none_or(|entry| info_serial > entry.info_serial);
        if need_info && info.is_none() {
            return AddResult::NeedInfo;
        }
        let old = self.addresses.get(&addr);
        if old.is_some_and(|old| a_info.kind < old.kind || a_info.ping_time < old.ping_time) {
            // Do not replace newer or masterserver entries with stale/backcompat entries.
            return AddResult::Obsolete;
        }
        let insert_addr = old.is_none_or(|old| old.secret != secret);
        let old_secret = old.filter(|old| old.secret != secret).map(|old| old.secret);
        if old.is_some_and(|old| !self.servers.contains_key(&old.secret)) {
            return AddResult::Inconsistent;
        }
        let info = info.filter(|_| need_info).map(Cow::into_owned);
        match self.servers.entry(secret) {
            hash_map::Entry::Vacant(v) => {
                let Some(info) = info else {
                    return AddResult::Inconsistent;
                };
                v.insert(Server {
                    addresses: vec![addr],
                    info_serial,
                    info,
                    community: community.copied(),
                });
            }
            hash_map::Entry::Occupied(mut o) => {
                let server = o.get_mut();
                if insert_addr {
                    server.addresses.push(addr);
                    server.addresses.sort_unstable();
                }
                if let Some(info) = info {
                    server.info_serial = info_serial;
                    server.info = info;
                    server.community = community.copied();
                }
            }
        }
        if let Some(old_secret) = old_secret {
            self.detach_address(addr, old_secret);
        }
        self.addresses.insert(addr, a_info);
        if insert_addr {
            AddResult::Added
        } else {
            AddResult::Refreshed
        }
    }
    fn detach_address(&mut self, addr: Addr, secret: ShortString) {
        if let Some(server) = self.servers.get_mut(&secret) {
            server.addresses.retain(|&a| a != addr);
            if server.addresses.is_empty() {
                self.servers.remove(&secret);
            }
        } else {
            error!("inconsistent server registry while detaching {addr}");
        }
    }
    fn remove(&mut self, addr: Addr, secret: ShortString) -> RemoveResult {
        match self.addresses.get(&addr) {
            Some(a_info) if secret == a_info.secret => {}
            _ => return RemoveResult::NotFound,
        }
        if !self.servers.contains_key(&secret) {
            return RemoveResult::Inconsistent;
        }
        self.addresses.remove(&addr);
        self.detach_address(addr, secret);
        RemoveResult::Removed
    }
    fn prune_before(&mut self, time: Timestamp, log: bool) {
        let remove: Vec<_> = self
            .addresses
            .iter()
            .filter(|(_, info)| info.ping_time < time)
            .map(|(&addr, _)| addr)
            .collect();
        for addr in remove {
            if log {
                debug!("removing {addr} due to timeout");
            }
            if let Some(info) = self.addresses.remove(&addr) {
                self.detach_address(addr, info.secret);
            }
        }
    }
    fn merge(&mut self, other: &Dump) {
        for (&addr, a_info) in &other.addresses {
            let Some(server) = other.servers.get(&a_info.secret) else {
                error!("inconsistent imported dump at {addr}");
                continue;
            };
            self.add(
                addr,
                a_info.clone(),
                server.info_serial,
                Some(Cow::Borrowed(&server.info)),
                server.community.as_ref(),
            );
        }
    }
    fn from_dump(dump: Dump) -> Result<Servers, FromDumpError> {
        let mut result = Servers {
            addresses: dump.addresses.into_iter().collect(),
            servers: dump
                .servers
                .into_iter()
                .map(|(secret, server)| {
                    (
                        secret,
                        Server {
                            addresses: vec![],
                            info_serial: server.info_serial,
                            info: server.info.into_owned(),
                            community: server.community,
                        },
                    )
                })
                .collect(),
        };
        // Fix up addresses in `Server` struct -- they're not serialized into a
        // `Dump`.
        for (&addr, a_info) in &result.addresses {
            result
                .servers
                .get_mut(&a_info.secret)
                .ok_or(FromDumpError)?
                .addresses
                .push(addr);
        }
        for server in result.servers.values_mut() {
            if server.addresses.is_empty() {
                return Err(FromDumpError);
            }
            server.addresses.sort_unstable();
        }
        Ok(result)
    }
}

#[derive(Clone, Debug)]
struct Server {
    pub addresses: Vec<Addr>,
    pub info_serial: i64,
    pub info: Box<json::value::RawValue>,
    pub community: Option<ShortString>,
}

async fn handle_periodic_reseed(challenger: Arc<Mutex<Challenger>>) {
    loop {
        tokio::time::sleep(Duration::from_secs(3600)).await;
        challenger
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner)
            .reseed();
    }
}

async fn read_dump(path: &Path, timekeeper: Timekeeper) -> Result<Dump<'static>, io::Error> {
    let mut buffer = Vec::new();
    let timestamp = timekeeper.translate_system_time(fs::metadata(path).await?.modified()?);
    buffer.clear();
    File::open(&path).await?.read_to_end(&mut buffer).await?;
    let mut dump: Dump = json::from_slice(&buffer)?;
    if dump
        .addresses
        .values()
        .any(|info| !dump.servers.contains_key(&info.secret))
    {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "dump has an address without server info",
        ));
    }
    dump.fixup_timestamps(timestamp)?;
    Ok(dump)
}

async fn read_dump_dir(path: &Path, timekeeper: Timekeeper) -> io::Result<Vec<Dump<'static>>> {
    let mut dir_entries = fs::read_dir(path).await?;
    let mut dumps = Vec::new();
    while let Some(entry) = dir_entries.next_entry().await? {
        let path = entry.path();
        if path.extension() != Some(OsStr::new("json")) {
            continue;
        }
        let dump = read_dump(&path, timekeeper).await?;
        dumps.push((path, dump));
    }
    dumps.sort_unstable_by(|(path1, _), (path2, _)| path1.cmp(path2));
    Ok(dumps.into_iter().map(|(_, dump)| dump).collect())
}

async fn overwrite_atomically(
    filename: &str,
    temp_filename: &str,
    content: &[u8],
) -> io::Result<()> {
    fs::write(temp_filename, content).await?;
    fs::rename(temp_filename, filename).await?;
    Ok(())
}

fn servers_json(config: &Config, now: Timestamp, mut servers: Servers) -> json::Result<String> {
    let mut serialized = SerializedServers::new(config.communities.as_deref());
    servers.prune_before(now.minus_seconds(SERVER_TIMEOUT_SECONDS), false);
    serialized.servers.extend(servers.servers.values().map(|s| {
        // Get the location of the first registered address. Since
        // the addresses are kept sorted, this is stable.
        let location = s
            .addresses
            .iter()
            .find_map(|addr| servers.addresses.get(addr).and_then(|info| info.location));
        SerializedServer::new(s, location)
    }));
    serialized.servers.sort_by_key(|s| s.addresses);
    Ok(json::to_string(&serialized)? + "\n")
}

async fn handle_test_servers_json(
    config: Arc<Config>,
    servers: Arc<Mutex<Servers>>,
    dumps_dir: Option<String>,
    timekeeper: Timekeeper,
) -> io::Result<String> {
    let now = timekeeper.now();
    let mut servers = servers
        .lock()
        .unwrap_or_else(std::sync::PoisonError::into_inner)
        .clone();
    let other_dumps = match &dumps_dir {
        Some(dir) => read_dump_dir(Path::new(dir), timekeeper).await?,
        None => Vec::new(),
    };
    for other_dump in &other_dumps {
        servers.merge(other_dump);
    }
    Ok(servers_json(&config, now, servers)?)
}

async fn handle_periodic_writeout(
    config: Arc<ArcSwap<Config>>,
    servers: Arc<Mutex<Servers>>,
    dumps_dir: Option<String>,
    dump_filename: Option<String>,
    addresses_filename: Option<String>,
    servers_filename: String,
    timekeeper: Timekeeper,
) -> io::Result<()> {
    let dump_filename = dump_filename.map(|f| {
        let tmp = format!("{}.tmp.{}", f, process::id());
        (f, tmp)
    });
    let addresses_filename = addresses_filename.map(|f| {
        let tmp = format!("{}.tmp.{}", f, process::id());
        (f, tmp)
    });
    let servers_filename_temp = &format!("{}.tmp.{}", servers_filename, process::id());

    let start = Instant::now();
    let mut iteration = 0;

    loop {
        let now = timekeeper.now();
        let config = config.load();
        let mut servers = {
            let mut servers = servers
                .lock()
                .unwrap_or_else(std::sync::PoisonError::into_inner);
            servers.prune_before(now.minus_seconds(SERVER_TIMEOUT_SECONDS), true);
            servers.clone()
        };
        if let Some((filename, filename_temp)) = &dump_filename {
            let json = json::to_string(&Dump::new(now, &servers))? + "\n";
            overwrite_atomically(filename, filename_temp, json.as_bytes()).await?;
        }
        {
            let other_dumps = match &dumps_dir {
                Some(dir) => read_dump_dir(Path::new(dir), timekeeper).await?,
                None => Vec::new(),
            };
            if let Some((filename, filename_temp)) = &addresses_filename {
                let mut non_backcompat_addrs: Vec<Addr> = Vec::new();
                non_backcompat_addrs.extend(servers.addresses.keys());
                let oldest = now.minus_seconds(SERVER_TIMEOUT_SECONDS);
                for other_dump in &other_dumps {
                    non_backcompat_addrs.extend(
                        other_dump
                            .addresses
                            .iter()
                            .filter(|(_, a_info)| {
                                a_info.kind != EntryKind::Backcompat && a_info.ping_time >= oldest
                            })
                            .map(|(addr, _)| addr),
                    );
                }
                non_backcompat_addrs.sort_unstable();
                non_backcompat_addrs.dedup();
                let json = json::to_string(&non_backcompat_addrs)? + "\n";
                overwrite_atomically(filename, filename_temp, json.as_bytes()).await?;
            }
            for other_dump in &other_dumps {
                servers.merge(other_dump);
            }
            drop(other_dumps);
            let json = servers_json(&config, now, servers)?;
            overwrite_atomically(&servers_filename, servers_filename_temp, json.as_bytes()).await?;
        }
        let elapsed = start.elapsed();
        if elapsed.as_secs() <= iteration {
            let remaining_ns = 1_000_000_000 - elapsed.subsec_nanos();
            time::sleep(Duration::new(0, remaining_ns)).await;
            iteration += 1;
        } else {
            iteration = elapsed.as_secs();
        }
    }
}

async fn handle_config_reread(
    config_location: ConfigLocation,
    config: Arc<ArcSwap<Config>>,
) -> io::Result<()> {
    #[cfg(not(unix))]
    {
        use std::future;

        // Do nothing. Config rereading isn't implemented on non-Unix OSs.
        future::pending().await
    }

    #[cfg(unix)]
    {
        use tokio::signal::unix::signal;
        use tokio::signal::unix::SignalKind;

        let mut sighup = signal(SignalKind::hangup())?;
        loop {
            sighup
                .recv()
                .await
                .ok_or_else(|| io::Error::other("SIGHUP stream ended"))?;

            // This is theoretically blocking, but it should™ be fine.
            match config_location.read() {
                Err(e) => {
                    error!("error re-reading config: {e}");
                }
                Ok(new_config) => {
                    config.store(Arc::new(new_config));
                    info!("successfully reloaded config");
                }
            }
        }
    }
}

async fn send_challenge(
    connless_request_token_7: Option<[u8; 4]>,
    socket: Arc<tokio::net::UdpSocket>,
    target: SocketAddr,
    challenge_secret: ShortString,
    challenge: ShortString,
) {
    let mut packet = Vec::with_capacity(128);
    if let Some(t) = connless_request_token_7 {
        packet.extend_from_slice(b"\x21");
        packet.extend_from_slice(&t);
        packet.extend_from_slice(b"\xff\xff\xff\xff\xff\xff\xff\xffchal");
    } else {
        packet.extend_from_slice(b"\xff\xff\xff\xff\xff\xff\xff\xff\xff\xffchal");
    }
    packet.extend_from_slice(challenge_secret.as_bytes());
    packet.push(0);
    packet.extend_from_slice(challenge.as_bytes());
    packet.push(0);
    if let Err(error) = socket.send_to(&packet, target).await {
        warn!("could not send challenge to {target}: {error}");
    }
}

fn handle_register(
    shared: &Shared,
    remote_addr: IpAddr,
    register: Register,
) -> Result<RegisterResponse, RegisterError> {
    let connless_request_token_7 = match register.address.protocol {
        Protocol::V5 | Protocol::V6 => None,
        Protocol::V7 => {
            let token_hex = register
                .connless_request_token
                .as_ref()
                .ok_or("registering with tw-0.7+udp:// requires header Connless-Token")?;
            let mut token = [0; 4];
            hex::decode_to_slice(token_hex.as_bytes(), &mut token).map_err(|e| {
                RegisterError::new(format!("invalid hex in Connless-Request-Token: {e}"))
            })?;
            Some(token)
        }
    };

    let addr = register.address.with_ip(remote_addr);

    if let Some(BanReason(reason)) = shared.config.is_banned(addr) {
        return Err(RegisterError::banned(reason));
    }

    let is_exempt = shared.config.is_exempt_from_port_forward_check(addr);
    let challenge = shared.challenge_for_addr(&addr)?;
    let correct_challenge = is_exempt
        || register
            .challenge_token
            .as_ref()
            .is_some_and(|ct| challenge.is_valid(ct));
    let should_send_challenge = !is_exempt
        && register
            .challenge_token
            .as_ref()
            .is_none_or(|ct| ct != challenge.current());

    let community = register
        .community_token
        .and_then(|t| shared.config.community_for_token(&t).transpose())
        .transpose()
        .map_err(RegisterError::new)?
        .map(ArrayString::from)
        .transpose()
        .map_err(|_| "invalid community name length")?;

    let result = if correct_challenge {
        let raw_info = register
            .info
            .map(|i| -> Result<_, RegisterError> {
                let info = i.as_object().ok_or("register info must be an object")?;

                // Normalize the JSON to strip any spaces etc.
                json::value::to_raw_value(&info)
                    .map_err(|_| RegisterError::internal("could not serialize registration info"))
            })
            .transpose()?;

        let add_result = shared.lock_servers().add(
            addr,
            AddrInfo {
                kind: EntryKind::Mastersrv,
                ping_time: shared.timekeeper.now(),
                location: shared.config.locations.lookup(addr.ip),
                secret: register.secret,
            },
            register.info_serial,
            raw_info.map(Cow::Owned),
            community.as_ref(),
        );
        match add_result {
            AddResult::Added => debug!("successfully registered {}", addr),
            AddResult::Refreshed | AddResult::NeedInfo => {}
            AddResult::Inconsistent => {
                return Err(RegisterError::internal("inconsistent server registry"))
            }
            AddResult::Obsolete => {
                warn!(
                    "received obsolete entry {}, shouldn't normally happen",
                    addr
                );
            }
        }
        if let AddResult::NeedInfo = add_result {
            RegisterResponse::NeedInfo
        } else {
            RegisterResponse::Success
        }
    } else {
        RegisterResponse::NeedChallenge
    };

    if should_send_challenge {
        if let RegisterResponse::Success = result {
            trace!("re-sending challenge to {}", addr);
        } else {
            trace!("sending challenge to {}", addr);
        }
        tokio::spawn(send_challenge(
            connless_request_token_7,
            shared.socket.clone(),
            addr.to_socket_addr(),
            register.challenge_secret,
            challenge.current,
        ));
    }

    Ok(result)
}

fn handle_delete(
    shared: &Shared,
    remote_addr: IpAddr,
    delete: &Delete,
) -> Result<RegisterResponse, RegisterError> {
    let addr = delete.address.with_ip(remote_addr);
    match shared.lock_servers().remove(addr, delete.secret) {
        RemoveResult::Removed => {
            debug!("successfully removed {}", addr);
            Ok(RegisterResponse::Success)
        }
        RemoveResult::NotFound => Err("could not find registered server".into()),
        RemoveResult::Inconsistent => Err(RegisterError::internal("inconsistent server registry")),
    }
}

fn parse_opt<T: str::FromStr>(
    headers: &warp::http::HeaderMap,
    name: &str,
) -> Result<Option<T>, RegisterError>
where
    T::Err: fmt::Display,
{
    headers
        .get(name)
        .map(|v| -> Result<T, RegisterError> {
            v.to_str()
                .map_err(|e| RegisterError::new(format!("invalid header {name}: {e}")))?
                .parse()
                .map_err(|e| RegisterError::new(format!("invalid header {name}: {e}")))
        })
        .transpose()
}
fn parse<T: str::FromStr>(headers: &warp::http::HeaderMap, name: &str) -> Result<T, RegisterError>
where
    T::Err: fmt::Display,
{
    parse_opt(headers, name)?
        .ok_or_else(|| RegisterError::new(format!("missing required header {name}")))
}

fn register_from_headers(
    headers: &warp::http::HeaderMap,
    info: &[u8],
) -> Result<Register, RegisterError> {
    Ok(Register {
        address: parse(headers, "Address")?,
        secret: parse(headers, "Secret")?,
        connless_request_token: parse_opt(headers, "Connless-Token")?,
        challenge_secret: parse(headers, "Challenge-Secret")?,
        challenge_token: parse_opt(headers, "Challenge-Token")?,
        community_token: parse_opt(headers, "Community-Token")?,
        info_serial: parse(headers, "Info-Serial")?,
        info: if info.is_empty() {
            None
        } else {
            match headers
                .typed_get::<headers::ContentType>()
                .map(mime::Mime::from)
            {
                Some(mime) if mime.essence_str() == mime::APPLICATION_JSON => {}
                _ => return Err(RegisterError::unsupported_media_type()),
            }
            Some(
                json::from_slice(info).map_err(|e| {
                    RegisterError::new(format!("Request body deserialize error: {e}"))
                })?,
            )
        },
    })
}

fn delete_from_headers(headers: &warp::http::HeaderMap) -> Result<Delete, RegisterError> {
    Ok(Delete {
        address: parse(headers, "Address")?,
        secret: parse(headers, "Secret")?,
    })
}

async fn recover(err: warp::Rejection) -> Result<impl warp::Reply, warp::Rejection> {
    use warp::http::StatusCode;
    let (e, status): (&dyn fmt::Display, _) = if err.is_not_found() {
        (&"Not found", StatusCode::NOT_FOUND)
    } else if let Some(e) = err.find::<warp::reject::MethodNotAllowed>() {
        (e, StatusCode::METHOD_NOT_ALLOWED)
    } else if let Some(e) = err.find::<warp::reject::InvalidHeader>() {
        (e, StatusCode::BAD_REQUEST)
    } else if let Some(e) = err.find::<warp::reject::MissingHeader>() {
        (e, StatusCode::BAD_REQUEST)
    } else if let Some(e) = err.find::<warp::reject::InvalidQuery>() {
        (e, StatusCode::BAD_REQUEST)
    } else if let Some(e) = err.find::<warp::filters::body::BodyDeserializeError>() {
        (e, StatusCode::BAD_REQUEST)
    } else if let Some(e) = err.find::<warp::reject::LengthRequired>() {
        (e, StatusCode::LENGTH_REQUIRED)
    } else if let Some(e) = err.find::<warp::reject::PayloadTooLarge>() {
        (e, StatusCode::PAYLOAD_TOO_LARGE)
    } else {
        return Err(err);
    };

    let response = RegisterResponse::Error(RegisterError::new(format!("{e}")));
    Ok(json_response(status, &response))
}

fn json_response(
    status: StatusCode,
    response: &RegisterResponse,
) -> Result<warp::http::Response<String>, warp::http::Error> {
    let (status, body) = match json::to_string(response) {
        Ok(body) => (status, body + "\n"),
        Err(error) => {
            error!("could not serialize HTTP response: {error}");
            (
                StatusCode::INTERNAL_SERVER_ERROR,
                "{\"status\":\"error\",\"message\":\"serialization failed\"}\n".to_owned(),
            )
        }
    };
    warp::http::Response::builder()
        .status(status)
        .header(warp::http::header::CONTENT_TYPE, "application/json")
        .body(body)
}

fn build_response<F>(f: F) -> Result<warp::http::Response<String>, warp::http::Error>
where
    F: FnOnce() -> Result<RegisterResponse, RegisterError> + UnwindSafe,
{
    let (http_status, body) = match panic::catch_unwind(f) {
        Ok(Ok(r)) => (StatusCode::OK, r),
        Ok(Err(e)) => (e.status(), RegisterResponse::Error(e)),
        Err(_) => (
            StatusCode::INTERNAL_SERVER_ERROR,
            RegisterResponse::Error("unexpected panic".into()),
        ),
    };
    json_response(http_status, &body)
}

#[derive(Clone)]
struct AssertUnwindSafe<T>(pub T);
impl<T> panic::UnwindSafe for AssertUnwindSafe<T> {}
impl<T> panic::RefUnwindSafe for AssertUnwindSafe<T> {}

macro_rules! fatal {
    ($($arg:tt)*) => {
        {
            eprintln!($($arg)*);
            process::exit(1);
        }
    }
}

fn command() -> App<'static, 'static> {
    let mut command = App::new("mastersrv")
        .about("Collects game server info via an HTTP endpoint and aggregates them.")
        .arg(Arg::with_name("listen")
            .long("listen")
            .value_name("ADDRESS")
            .default_value("[::]:8080")
            .help("Listen address for the HTTP endpoint.")
        )
        .arg(Arg::with_name("connecting-ip-header")
            .long("connecting-ip-header")
            .value_name("HEADER")
            .help("HTTP header to use to determine the client IP address.")
        )
        .arg(Arg::with_name("locations")
            .long("locations")
            .value_name("LOCATIONS")
            .help("IP to continent locations database filename (libloc format, can be obtained from https://location.ipfire.org/databases/1/location.db.xz).")
            .conflicts_with("config")
        )
        .arg(Arg::with_name("config")
            .long("config")
            .value_name("CONFIG")
            .help("TOML config (can be re-read using SIGHUP signal)")
        )
        .arg(Arg::with_name("write-addresses")
            .long("write-addresses")
            .value_name("FILENAME")
            .help("Dump all new-style addresses to a file each second.")
        )
        .arg(Arg::with_name("write-dump")
            .long("write-dump")
            .value_name("DUMP")
            .help("Dump the internal state to a JSON file each second.")
        )
        .arg(Arg::with_name("read-write-dump")
            .long("read-write-dump")
            .value_name("DUMP")
            .conflicts_with("write-dump")
            .help("Dump the internal state to a JSON file each second, but also read it at the start.")
        )
        .arg(Arg::with_name("read-dump-dir")
            .long("read-dump-dir")
            .takes_value(true)
            .value_name("DUMP_DIR")
            .help("Read dumps from other mastersrv instances from the specified directory (looking only at *.json files).")
        )
        .arg(Arg::with_name("test-servers-route")
            .long("test-servers-route")
            .help("Enable /ddnet/15/test-servers.json route for testing")
        )
        .arg(Arg::with_name("out")
            .long("out")
            .value_name("OUT")
            .default_value("servers.json")
            .help("Output file for the aggregated server list in a DDNet 15.5+ compatible format.")
        );

    if cfg!(unix) {
        command = command.arg(
            Arg::with_name("listen-unix")
                .long("listen-unix")
                .value_name("PATH")
                .requires("connecting-ip-header")
                .conflicts_with("listen")
                .help("Listen on the specified Unix domain socket."),
        );
    }

    command
}

// TODO: put active part masterservers on a different domain?
#[tokio::main]
async fn main() -> io::Result<()> {
    env_logger::init();
    let matches = command().get_matches();

    let listen_address = value_t_or_exit!(matches.value_of("listen"), SocketAddr);
    let connecting_ip_header = matches
        .value_of("connecting-ip-header")
        .map(std::borrow::ToOwned::to_owned);
    let listen_unix = if cfg!(unix) {
        matches.value_of("listen-unix")
    } else {
        None
    };
    let read_dump_dir = matches
        .value_of("read-dump-dir")
        .map(std::borrow::ToOwned::to_owned);
    let read_write_dump = matches
        .value_of("read-write-dump")
        .map(std::borrow::ToOwned::to_owned);
    let test_servers_route = matches.is_present("test-servers-route");
    let config_filename = matches.value_of("config");

    let config_location = match (config_filename, matches.value_of("locations")) {
        (None, None) => ConfigLocation::None,
        (None, Some(l)) => ConfigLocation::LocationsFileParameter(l.into()),
        (Some(f), None) => ConfigLocation::File(f.into()),
        (Some(_), Some(_)) => unreachable!(),
    };
    let config = Arc::new(ArcSwap::from_pointee(
        config_location.read().unwrap_or_else(|err| {
            fatal!("couldn't read config: {}", err);
        }),
    ));
    let timekeeper = Timekeeper::new();
    let challenger = Arc::new(Mutex::new(Challenger::new()));
    let mut servers = Servers::new();
    if let Some(path) = &read_write_dump {
        match read_dump(Path::new(&path), timekeeper).await {
            Ok(dump) => {
                if let Ok(read_servers) = Servers::from_dump(dump) {
                    info!("successfully read previous dump");
                    servers = read_servers;
                } else {
                    error!("previous dump was inconsistent");
                }
            }
            Err(e) => error!("couldn't read previous dump: {}", e),
        }
    }
    let servers = Arc::new(Mutex::new(servers));
    let socket = Arc::new(tokio::net::UdpSocket::bind("[::]:0").await?);
    let socket = AssertUnwindSafe(socket);

    let task_reseed = tokio::spawn(handle_periodic_reseed(challenger.clone()));
    let task_writeout = tokio::spawn(handle_periodic_writeout(
        config.clone(),
        servers.clone(),
        read_dump_dir.clone(),
        matches
            .value_of("write-dump")
            .map(std::borrow::ToOwned::to_owned)
            .or(read_write_dump),
        matches
            .value_of("write-addresses")
            .map(std::borrow::ToOwned::to_owned),
        matches
            .value_of("out")
            .ok_or_else(|| io::Error::other("missing output filename"))?
            .to_owned(),
        timekeeper,
    ));
    let task_reread = tokio::spawn(handle_config_reread(config_location, config.clone()));

    let task_server = start_server(
        RouteContext {
            config,
            servers,
            challenger,
            socket,
            timekeeper,
        },
        connecting_ip_header,
        read_dump_dir,
        test_servers_route,
        listen_address,
        listen_unix,
    )
    .await?;

    tokio::select! {
        result = task_reseed => result.map_err(io::Error::other)?,
        result = task_writeout => result.map_err(io::Error::other)??,
        result = task_reread => result.map_err(io::Error::other)??,
        result = task_server => result.map_err(io::Error::other)?,
    }
    Err(io::Error::other("masterserver task unexpectedly ended"))
}

struct RouteContext {
    config: Arc<ArcSwap<Config>>,
    servers: Arc<Mutex<Servers>>,
    challenger: Arc<Mutex<Challenger>>,
    socket: AssertUnwindSafe<Arc<tokio::net::UdpSocket>>,
    timekeeper: Timekeeper,
}

#[derive(Debug)]
struct TestServersError;
impl warp::reject::Reject for TestServersError {}

fn resolve_connecting_addr(
    connecting_ip_header: Option<&str>,
    addr: Option<SocketAddr>,
    headers: &warp::http::HeaderMap,
) -> Result<IpAddr, RegisterError> {
    let mut addr = if let Some(header) = connecting_ip_header {
        headers
            .get(header)
            .ok_or_else(|| RegisterError::new(format!("missing {header} header")))?
            .to_str()
            .map_err(|_| RegisterError::from("non-ASCII in connecting IP header"))?
            .parse()
            .map_err(|e| RegisterError::new(format!("{e}")))?
    } else {
        addr.ok_or("missing remote address")?.ip()
    };
    if let IpAddr::V6(v6) = addr {
        if let Some(v4) = v6.to_ipv4_mapped() {
            addr = IpAddr::from(v4);
        }
    }
    Ok(addr)
}

async fn start_server(
    ctx: RouteContext,
    connecting_ip_header: Option<String>,
    read_dump_dir: Option<String>,
    test_servers_route: bool,
    listen_address: SocketAddr,
    listen_unix: Option<&str>,
) -> io::Result<tokio::task::JoinHandle<()>> {
    let RouteContext {
        config,
        servers,
        challenger,
        socket,
        timekeeper,
    } = ctx;
    let register = warp::path!("ddnet" / "15" / "register")
        .and(warp::post())
        .and(warp::header::headers_cloned())
        .and(warp::addr::remote())
        .and(warp::body::content_length_limit(32 * 1024)) // limit body size to 32 KiB
        .and(warp::body::bytes())
        .map({
            let config = config.clone();
            let servers = servers.clone();
            move |headers: warp::http::HeaderMap, addr: Option<SocketAddr>, info: bytes::Bytes| {
                build_response(|| {
                    let config = config.load();
                    let shared = Shared {
                        challenger: &challenger,
                        config: &config,
                        servers: &servers,
                        socket: &socket.0,
                        timekeeper,
                    };
                    let addr = resolve_connecting_addr(connecting_ip_header.as_deref(), addr, &headers)?;
                    match headers.get("Action").map(warp::http::HeaderValue::as_bytes) {
                        None => {
                            let register = register_from_headers(&headers, &info)?;
                            handle_register(&shared, addr, register)
                        }
                        Some(b"delete") => {
                            let delete = delete_from_headers(&headers)?;
                            handle_delete(&shared, addr, &delete)
                        }
                        Some(action) => {
                            Err(RegisterError::new(format!("Unknown Action header value {:?} (must either not be present or have value \"delete\"", String::from_utf8_lossy(action))))
                        }
                    }
                })
            }
        });
    let test_servers = warp::path!("ddnet" / "15" / "test-servers.json")
        .and(warp::get())
        .and_then({
            let config = config.clone();
            let servers = servers.clone();
            let read_dump_dir = read_dump_dir.clone();
            move || {
                let config = config.clone();
                let servers = servers.clone();
                let read_dump_dir = read_dump_dir.clone();
                async move {
                    if test_servers_route {
                        handle_test_servers_json(
                            config.load_full(),
                            servers,
                            read_dump_dir,
                            timekeeper,
                        )
                        .await
                        .map_err(|error| {
                            error!("could not build test servers JSON: {error}");
                            warp::reject::custom(TestServersError)
                        })
                    } else {
                        Err(warp::reject())
                    }
                }
            }
        });
    let server = warp::serve(register.or(test_servers).recover(recover));

    let task_server = if let Some(path) = listen_unix {
        #[cfg(unix)]
        {
            use tokio::net::UnixListener;
            use tokio_stream::wrappers::UnixListenerStream;
            let _ = fs::remove_file(path).await;
            let unix_socket = UnixListener::bind(path)?;
            tokio::spawn(server.run_incoming(UnixListenerStream::new(unix_socket)))
        }
        #[cfg(not(unix))]
        {
            let _ = path;
            unreachable!();
        }
    } else {
        tokio::spawn(server.run(listen_address))
    };

    Ok(task_server)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::Ipv4Addr;

    fn entry(secret: ShortString, kind: EntryKind, millis: i64) -> AddrInfo {
        AddrInfo {
            kind,
            ping_time: Timestamp(millis),
            location: None,
            secret,
        }
    }

    #[test]
    fn register_refresh_replace_and_prune_keep_both_indexes_consistent(
    ) -> Result<(), Box<dyn std::error::Error>> {
        let mut servers = Servers::new();
        let addr = Addr {
            ip: Ipv4Addr::LOCALHOST.into(),
            port: 8303,
            protocol: Protocol::V6,
        };
        let other = Addr { port: 8304, ..addr };
        let first = ShortString::from("first").map_err(|_| "invalid first secret")?;
        let second = ShortString::from("second").map_err(|_| "invalid second secret")?;
        let raw = json::value::to_raw_value(&json::json!({"name":"fixture"}))?;
        let info = || Some(Cow::Borrowed(raw.as_ref()));
        assert!(matches!(
            servers.add(addr, entry(first, EntryKind::Mastersrv, 10), 0, None, None),
            AddResult::NeedInfo
        ));
        assert!(servers.addresses.is_empty());
        assert!(matches!(
            servers.add(
                addr,
                entry(first, EntryKind::Mastersrv, 10),
                0,
                info(),
                None
            ),
            AddResult::Added
        ));
        assert!(matches!(
            servers.add(other, entry(first, EntryKind::Mastersrv, 20), 0, None, None),
            AddResult::Added
        ));
        assert!(matches!(
            servers.add(addr, entry(first, EntryKind::Mastersrv, 21), 0, None, None),
            AddResult::Refreshed
        ));
        assert!(matches!(
            servers.add(addr, entry(first, EntryKind::Backcompat, 22), 0, None, None),
            AddResult::Obsolete
        ));
        assert!(matches!(
            servers.add(
                addr,
                entry(second, EntryKind::Mastersrv, 30),
                0,
                info(),
                None
            ),
            AddResult::Added
        ));
        assert_eq!(
            servers.servers.get(&first).map(|s| s.addresses.as_slice()),
            Some(&[other][..])
        );
        assert_eq!(
            servers.servers.get(&second).map(|s| s.addresses.as_slice()),
            Some(&[addr][..])
        );
        assert!(matches!(
            servers.remove(addr, first),
            RemoveResult::NotFound
        ));
        servers.prune_before(Timestamp(25), false);
        assert_eq!(servers.addresses.len(), 1);
        assert!(!servers.servers.contains_key(&first));
        assert!(matches!(
            servers.remove(addr, second),
            RemoveResult::Removed
        ));
        assert!(servers.addresses.is_empty() && servers.servers.is_empty());
        Ok(())
    }

    #[test]
    fn timestamp_translation_rejects_overflow() {
        assert_eq!(
            Timestamp(100).difference_added(Timestamp(150), Timestamp(200)),
            Some(Timestamp(50))
        );
        assert_eq!(
            Timestamp(i64::MAX).difference_added(Timestamp(1), Timestamp(0)),
            None
        );
        assert_eq!(
            Timestamp(i64::MIN).difference_added(Timestamp(0), Timestamp(1)),
            None
        );
    }

    #[test]
    fn missing_remote_address_is_bad_request() {
        let headers = warp::http::HeaderMap::new();
        assert!(
            matches!(resolve_connecting_addr(None, None, &headers), Err(error) if error.status() == StatusCode::BAD_REQUEST)
        );
        assert_eq!(
            resolve_connecting_addr(
                None,
                Some(SocketAddr::from((Ipv4Addr::LOCALHOST, 1234))),
                &headers
            )
            .ok(),
            Some(IpAddr::V4(Ipv4Addr::LOCALHOST))
        );
    }
}
