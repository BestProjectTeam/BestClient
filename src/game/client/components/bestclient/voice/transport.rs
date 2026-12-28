use quinn::{ClientConfig, Endpoint, TransportConfig};
use std::ffi::{c_char, CStr};
use std::net::{IpAddr, SocketAddr};
use std::sync::atomic::{AtomicI32, Ordering};
use std::sync::{mpsc, Arc, OnceLock};
use std::time::Duration;
use tokio::runtime::Runtime;
use tokio::task::JoinHandle;
use tokio::time::timeout;

static RUNTIME: OnceLock<Option<Runtime>> = OnceLock::new();
const MAX_INCOMING: usize = 16384;

struct VoiceTransport {
    outgoing: tokio::sync::mpsc::Sender<Vec<u8>>,
    incoming: mpsc::Receiver<Vec<u8>>,
    latency: Arc<AtomicI32>,
    task: JoinHandle<()>,
}

fn config(addr: SocketAddr) -> Option<ClientConfig> {
    #[cfg(not(debug_assertions))]
    let _ = addr;
    let roots = rustls::RootCertStore::from_iter(webpki_roots::TLS_SERVER_ROOTS.iter().cloned());
    #[cfg(debug_assertions)]
    let roots = if let Some(path) =
        std::env::var_os("BC_VOICE_TEST_CA").filter(|_| addr.ip().is_loopback())
    {
        use rustls::pki_types::{pem::PemObject, CertificateDer};
        let mut roots = roots;
        roots.add(CertificateDer::from_pem_file(path).ok()?).ok()?;
        roots
    } else {
        roots
    };
    #[cfg(all(target_os = "linux", target_arch = "x86_64"))]
    let provider = rustls::crypto::aws_lc_rs::default_provider();
    #[cfg(not(all(target_os = "linux", target_arch = "x86_64")))]
    let provider = rustls::crypto::ring::default_provider();
    let mut tls = rustls::ClientConfig::builder_with_provider(Arc::new(provider))
        .with_protocol_versions(&[&rustls::version::TLS13])
        .ok()?
        .with_root_certificates(roots)
        .with_no_client_auth();
    tls.alpn_protocols = vec![b"bestclient-voice/5".to_vec()];
    let crypto = quinn::crypto::rustls::QuicClientConfig::try_from(tls).ok()?;
    let mut config = ClientConfig::new(Arc::new(crypto));
    let mut transport = TransportConfig::default();
    transport
        .max_concurrent_bidi_streams(0u8.into())
        .max_concurrent_uni_streams(4u8.into())
        .datagram_receive_buffer_size(Some(128 * 1024))
        .datagram_send_buffer_size(32 * 1024);
    config.transport_config(Arc::new(transport));
    Some(config)
}

fn server_name(address: &str) -> Option<String> {
    if let Ok(addr) = address.parse::<SocketAddr>() {
        return Some(addr.ip().to_string());
    }
    if let Ok(ip) = address.trim_matches(['[', ']']).parse::<IpAddr>() {
        return Some(ip.to_string());
    }
    let host = address.split_once(':').map_or(address, |(h, _)| h);
    (!host.is_empty()).then(|| host.to_owned())
}

async fn run(
    addr: SocketAddr,
    name: String,
    mut outgoing: tokio::sync::mpsc::Receiver<Vec<u8>>,
    incoming: mpsc::SyncSender<Vec<u8>>,
    latency: Arc<AtomicI32>,
) -> Option<()> {
    let bind = if addr.is_ipv4() {
        "0.0.0.0:0"
    } else {
        "[::]:0"
    };
    let mut endpoint = Endpoint::client(bind.parse().ok()?).ok()?;
    endpoint.set_default_client_config(config(addr)?);
    let connecting = endpoint.connect(addr, &name).ok()?;
    let conn = timeout(Duration::from_secs(6), connecting)
        .await
        .ok()?
        .ok()?;
    conn.max_datagram_size().filter(|size| *size >= 512)?;
    latency.store(conn.rtt().as_millis().min(999) as i32, Ordering::Release);
    let receive_lists = async {
        while let Ok(mut stream) = conn.accept_uni().await {
            let data = timeout(Duration::from_secs(3), stream.read_to_end(MAX_INCOMING))
                .await
                .ok()?
                .ok()?;
            let _ = incoming.try_send(data);
        }
        Some(())
    };
    tokio::pin!(receive_lists);
    loop {
        tokio::select! {
            _ = &mut receive_lists => return None,
            message = outgoing.recv() => {
                conn.send_datagram(message?.into()).ok()?;
            }
            message = conn.read_datagram() => {
                let data = message.ok()?;
                if data.len() <= MAX_INCOMING {
                    let _ = incoming.try_send(data.to_vec());
                }
            }
        }
    }
}

#[no_mangle]
unsafe extern "C" fn bc_voice_open(
    destination: *const c_char,
    address: *const c_char,
) -> *mut VoiceTransport {
    let open = || {
        let addr = unsafe { CStr::from_ptr(destination) }
            .to_str()
            .ok()?
            .parse()
            .ok()?;
        let name = server_name(unsafe { CStr::from_ptr(address) }.to_str().ok()?)?;
        let runtime = RUNTIME
            .get_or_init(|| {
                tokio::runtime::Builder::new_multi_thread()
                    .worker_threads(2)
                    .enable_all()
                    .build()
                    .ok()
            })
            .as_ref()?;
        let (outgoing, rx) = tokio::sync::mpsc::channel(32);
        let (tx, incoming) = mpsc::sync_channel(256);
        let latency = Arc::new(AtomicI32::new(-1));
        let state = latency.clone();
        let task = runtime.spawn(async move {
            run(addr, name, rx, tx, state).await;
        });
        Some(Box::into_raw(Box::new(VoiceTransport {
            outgoing,
            incoming,
            latency,
            task,
        })))
    };
    open().unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
unsafe extern "C" fn bc_voice_close(handle: *mut VoiceTransport) {
    let transport = unsafe { Box::from_raw(handle) };
    transport.task.abort();
}

#[no_mangle]
unsafe extern "C" fn bc_voice_status(handle: *const VoiceTransport) -> i32 {
    let transport = unsafe { &*handle };
    if transport.task.is_finished() {
        -2
    } else {
        transport.latency.load(Ordering::Acquire)
    }
}

#[no_mangle]
unsafe extern "C" fn bc_voice_send(handle: *const VoiceTransport, data: *const u8, len: usize) {
    let transport = unsafe { &*handle };
    if len > 0 && len <= 1100 {
        let bytes = unsafe { std::slice::from_raw_parts(data, len) };
        let _ = transport.outgoing.try_send(bytes.to_vec());
    }
}

#[no_mangle]
unsafe extern "C" fn bc_voice_recv(
    handle: *const VoiceTransport,
    buf: *mut u8,
    capacity: usize,
) -> i32 {
    let transport = unsafe { &*handle };
    if let Ok(data) = transport.incoming.try_recv() {
        if data.len() <= capacity {
            if let Ok(len) = i32::try_from(data.len()) {
                unsafe { std::ptr::copy_nonoverlapping(data.as_ptr(), buf, data.len()) };
                return len;
            }
        }
    }
    0
}
