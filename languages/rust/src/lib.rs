//! # fss — Rust language binding for the Federated Simulation Standard
//!
//! This is a **language binding** (per `languages/README.md`): the
//! carrier-agnostic glue that lets a model written in Rust be an FSS node. It
//! mirrors the reference C ABI (`abi/include/fss/*.h`) as `#[repr(C)]` types and
//! provides the scaffolding to author an **artefact** — a `cdylib` the
//! binary-loader transports (`transports/inproc`, …) `dlopen` and drive.
//!
//! It is deliberately NOT a self-contained loopback demo (those were removed):
//! an artefact built with this binding is loaded by a real transport and
//! federated against models in other languages. See `examples/` for consumers.
//!
//! ## Authoring an artefact
//!
//! ```ignore
//! use fss::{Artefact, Carrier, Endpoint, Node, FSS_SEND_OK};
//!
//! struct MyTarget { node: Node }
//!
//! impl Artefact for MyTarget {
//!     fn create(_name: &str) -> Self {
//!         let mut node = Node::new();
//!         node.add_endpoint("in", |c: &mut Carrier| {
//!             // mutate c.data() in place, return a status
//!             FSS_SEND_OK
//!         });
//!         MyTarget { node }
//!     }
//!     fn get_endpoint(&mut self, name: &str) -> *mut Endpoint {
//!         self.node.endpoint_ptr(name)
//!     }
//! }
//!
//! fss::fss_export_artefact!(MyTarget);   // emits fss_create / fss_get_endpoint / fss_destroy
//! ```
//!
//! ## Authoring an initiator (outbound + start hook)
//!
//! An initiator holds an OUTBOUND endpoint (the transport installs its `send` at
//! bind) and a START hook on the standard `fss/sim` port; on `Started` it emits
//! its carriers autonomously — the "send N on start" the central-deploy host
//! relies on:
//!
//! ```ignore
//! let mut node = Node::new();
//! node.add_outbound("socket");
//! let socket = node.endpoint_ptr("socket");          // stable; send filled at bind
//! node.on_start(move || {
//!     for i in 0..16 {
//!         let mut c = /* build the carrier */;
//!         unsafe { fss::send_on(socket, &mut c); }   // out to the bound peer
//!     }
//! });
//! ```

use std::collections::HashMap;
use std::ffi::c_void;
use std::os::raw::c_int;

/// Transport status codes (mirror `enum` in `abi/include/fss/transport_abi.h`).
pub const FSS_SEND_OK: c_int = 0;
pub const FSS_SEND_UNBOUND: c_int = 1;
pub const FSS_SEND_NO_RECEIVER: c_int = 2;

/// sim::EventCode values (atoms/sim/EventCode.libsonnet default_encoding) at
/// byte 0 of a sim::event carrier.
pub const SIM_BOUND: u32 = 0;
pub const SIM_ELABORATED: u32 = 1;
pub const SIM_STARTED: u32 = 2;
pub const SIM_STOPPED: u32 = 5;

/// Mirror of `fss_carrier_t` (`abi/include/fss/carrier.h`). `data_ptr`/`meta_ptr`
/// are process pointers in memory (offsets on the wire). Strict 40-byte layout.
#[repr(C)]
pub struct Carrier {
    pub id: u64,
    pub data_ptr: *mut c_void,
    pub data_size: u64,
    pub meta_ptr: *mut c_void,
    pub meta_size: u64,
}

impl Carrier {
    /// The data region as a byte slice (empty if null/zero-length).
    ///
    /// # Safety
    /// The carrier must be valid for the duration of the call (the FSS carrier
    /// lifetime contract: valid only inside `receive`).
    pub unsafe fn data(&self) -> &[u8] {
        if self.data_ptr.is_null() || self.data_size == 0 {
            &[]
        } else {
            std::slice::from_raw_parts(self.data_ptr as *const u8, self.data_size as usize)
        }
    }

    /// Mutable view of the data region (for in-place response / mutation).
    ///
    /// # Safety
    /// As [`Carrier::data`]; the caller must not retain the slice past `receive`.
    pub unsafe fn data_mut(&mut self) -> &mut [u8] {
        if self.data_ptr.is_null() || self.data_size == 0 {
            &mut []
        } else {
            std::slice::from_raw_parts_mut(self.data_ptr as *mut u8, self.data_size as usize)
        }
    }
}

/// Delivery callback — both inbound (`receive`) and outbound (`send`).
/// `Option<extern "C" fn ...>` is FFI-identical to the C function pointer
/// (`NULL` = `None`), matching `fss_carrier_fn`.
pub type CarrierFn = unsafe extern "C" fn(self_: *mut c_void, carrier: *mut Carrier) -> c_int;

/// Mirror of `fss_endpoint_t` (`abi/include/fss/endpoint.h`). 32-byte layout.
/// `send`/`send_ctx` are installed by the transport at bind; the binding only
/// ever fills `self_`/`receive`.
#[repr(C)]
pub struct Endpoint {
    pub self_: *mut c_void,
    pub receive: Option<CarrierFn>,
    pub send: Option<CarrierFn>,
    pub send_ctx: *mut c_void,
}

/// A Rust receive handler: invoked with the inbound carrier, returns a status.
type Handler = Box<dyn FnMut(&mut Carrier) -> c_int>;

/// One endpoint plus its Rust handler, heap-pinned (stable address) so the C
/// `Endpoint.self_` pointer we hand the transport stays valid.
struct EndpointEntry {
    ep: Endpoint,
    handler: Handler,
}

/// Static trampoline installed as `Endpoint.receive`: recovers the entry from
/// `self_` and dispatches to the Rust handler.
unsafe extern "C" fn receive_trampoline(self_: *mut c_void, carrier: *mut Carrier) -> c_int {
    if self_.is_null() || carrier.is_null() {
        return FSS_SEND_NO_RECEIVER;
    }
    let entry = &mut *(self_ as *mut EndpointEntry);
    (entry.handler)(&mut *carrier)
}

/// An FSS node: a set of named endpoints, each with a Rust receive handler.
/// An artefact owns a `Node` and resolves endpoints from it by name.
#[derive(Default)]
pub struct Node {
    endpoints: HashMap<String, Box<EndpointEntry>>,
}

impl Node {
    pub fn new() -> Self {
        Node { endpoints: HashMap::new() }
    }

    /// Register an inbound endpoint named `name` whose `receive` runs `handler`.
    pub fn add_endpoint<F>(&mut self, name: &str, handler: F)
    where
        F: FnMut(&mut Carrier) -> c_int + 'static,
    {
        let mut entry = Box::new(EndpointEntry {
            ep: Endpoint {
                self_: std::ptr::null_mut(),
                receive: Some(receive_trampoline),
                send: None,
                send_ctx: std::ptr::null_mut(),
            },
            handler: Box::new(handler),
        });
        // self_ points at the heap-pinned entry (stable across the Box move into
        // the map: only the Box pointer moves, not the EndpointEntry).
        entry.ep.self_ = (&mut *entry as *mut EndpointEntry) as *mut c_void;
        self.endpoints.insert(name.to_string(), entry);
    }

    /// Register an OUTBOUND endpoint named `name`: it carries no receive handler
    /// (nothing is delivered inbound on an outbound endpoint); the transport
    /// installs `send`/`send_ctx` on it at bind, and the model sends on it via
    /// [`send_on`] (typically from a [`Node::on_start`] hook).
    pub fn add_outbound(&mut self, name: &str) {
        let entry = Box::new(EndpointEntry {
            ep: Endpoint {
                self_: std::ptr::null_mut(),
                receive: None, // outbound: no inbound delivery
                send: None,    // installed by the transport at bind
                send_ctx: std::ptr::null_mut(),
            },
            handler: Box::new(|_| FSS_SEND_NO_RECEIVER), // never invoked (receive = None)
        });
        self.endpoints.insert(name.to_string(), entry);
    }

    /// Register a start hook on the standard `fss/sim` control port: `f` runs
    /// once a `sim::event{Started}` carrier is delivered there (the host closing
    /// the bind window).  An initiator captures its outbound endpoint pointer(s)
    /// by move and emits its frames from `f` — the autonomous "send N on start"
    /// the central-deploy host relies on.
    pub fn on_start<F>(&mut self, mut f: F)
    where
        F: FnMut() + 'static,
    {
        self.add_endpoint("fss/sim", move |c: &mut Carrier| {
            // SAFETY: the carrier is valid for the duration of this call.
            let data = unsafe { c.data() };
            if data.len() >= 4 {
                let code = u32::from_le_bytes([data[0], data[1], data[2], data[3]]);
                if code == SIM_STARTED {
                    f();
                }
            }
            FSS_SEND_OK
        });
    }

    /// Resolve a named endpoint to a stable `*mut Endpoint` (or null).
    /// The transport installs `send`/`send_ctx` on the returned struct at bind.
    pub fn endpoint_ptr(&mut self, name: &str) -> *mut Endpoint {
        match self.endpoints.get_mut(name) {
            Some(e) => &mut e.ep as *mut Endpoint,
            None => std::ptr::null_mut(),
        }
    }
}

/// Send a carrier on an outbound endpoint whose `send`/`send_ctx` the transport
/// installed at bind.  Returns the transport status, or `FSS_SEND_UNBOUND` if
/// nothing is bound yet.
///
/// # Safety
/// `ep` must be a valid endpoint pointer (e.g. from [`Node::endpoint_ptr`]) and
/// `carrier` a valid carrier for the duration of the call.
pub unsafe fn send_on(ep: *mut Endpoint, carrier: *mut Carrier) -> c_int {
    if ep.is_null() {
        return FSS_SEND_UNBOUND;
    }
    let e = &*ep;
    match e.send {
        Some(send) => send(e.send_ctx, carrier),
        None => FSS_SEND_UNBOUND,
    }
}

/// Implemented by an artefact type; `fss_export_artefact!` wires it to the C ABI.
pub trait Artefact {
    /// Construct the artefact (the transport passes its instance name).
    fn create(name: &str) -> Self
    where
        Self: Sized;
    /// Resolve a named endpoint (typically `self.node.endpoint_ptr(name)`).
    fn get_endpoint(&mut self, name: &str) -> *mut Endpoint;
}

/// Emit the C artefact ABI (`fss_create` / `fss_get_endpoint` / `fss_destroy`)
/// for a type implementing [`Artefact`]. Place once in an artefact `cdylib`.
#[macro_export]
macro_rules! fss_export_artefact {
    ($t:ty) => {
        /// # Safety: called by the transport with a valid name (or null).
        #[no_mangle]
        pub unsafe extern "C" fn fss_create(
            _transport: *mut ::core::ffi::c_void,
            name: *const ::core::ffi::c_char,
        ) -> *mut ::core::ffi::c_void {
            let n = if name.is_null() {
                String::new()
            } else {
                ::core::ffi::CStr::from_ptr(name).to_string_lossy().into_owned()
            };
            let boxed: Box<$t> = Box::new(<$t as $crate::Artefact>::create(&n));
            Box::into_raw(boxed) as *mut ::core::ffi::c_void
        }

        /// # Safety: `node` is a handle returned by `fss_create`.
        #[no_mangle]
        pub unsafe extern "C" fn fss_get_endpoint(
            node: *mut ::core::ffi::c_void,
            name: *const ::core::ffi::c_char,
        ) -> *mut $crate::Endpoint {
            if node.is_null() || name.is_null() {
                return ::core::ptr::null_mut();
            }
            let art = &mut *(node as *mut $t);
            let nm = ::core::ffi::CStr::from_ptr(name).to_string_lossy();
            <$t as $crate::Artefact>::get_endpoint(art, &nm)
        }

        /// # Safety: `node` is a handle returned by `fss_create`.
        #[no_mangle]
        pub unsafe extern "C" fn fss_destroy(node: *mut ::core::ffi::c_void) {
            if !node.is_null() {
                drop(Box::from_raw(node as *mut $t));
            }
        }
    };
}

// ===========================================================================
// Time-sync: a native-Rust windowed invented clock (the non-C++ analogue of the
// SystemC binding's sc_sync_window).  A Rust model has no kernel, so its clock is
// INVENTED — a `now` counter a background thread advances.  To be a first-class
// federation timing peer it must HONOUR the time::window protocol on `fss/time`:
//
//   * receive a peer's window (time::Unit, time::Lower, time::Upper): "run at
//     least to Lower, do NOT pass Upper".  We track the min Upper over peers as
//     our `granted_upper` and never advance past it.
//   * advance `now` toward granted_upper in quantum steps, and after each step
//     send the peer OUR window {now, now+quantum} so it can extend — the
//     symmetric one-way exchange.  When `now` reaches granted_upper we block
//     until a peer extends it.
//   * on stop, send an open_window (Upper = UINT64_MAX sentinel) to every peer —
//     the detach that cascades teardown (a peer whose producer/consumer is gone
//     stops too).
//
// The per-hop skew stays within one quantum (worst-case bounded by cross-thread
// window-delivery lag); each node prints the same machine-checkable line the
// SystemC binding does, asserted by the federation test.
//
// Carrier: time::window (core_protocols/time-sync/window.jsonnet) — FSS_TIME_ID,
// wire layout int32 Unit@0, uint64 Lower@8, uint64 Upper@16 (24 bytes).  These
// mirror the generated fss/core_protocols/time_sync.h; a layout test pins them.

use std::sync::{Arc, Condvar, Mutex};
use std::thread::JoinHandle;

/// The time::window carrier id (FSS_TIME_ID, from window.jsonnet).  A fixed core
/// protocol the binding owns, like [`SIM_STARTED`]; must match the generated
/// `fss/core_protocols/time_sync.h`.
pub const FSS_TIME_ID: u64 = 0xf13a_7a68_c87a_6127;

/// The sim::event carrier id (FSS_SIM_ID, from sim/event.jsonnet).
pub const FSS_SIM_ID: u64 = 0x893d_9179_e7c9_9450;

/// The config::param_request carrier id (from config/param_request.jsonnet).  A
/// fixed core protocol the binding owns; must match the generated
/// `fss/core_protocols/config.h` (FSS_CONFIG_ID).
pub const FSS_CONFIG_ID: u64 = 0x1f3d_d8fa_e716_1678;

/// config::ParamValue byte offset (param_request.jsonnet: OpCode@0, ParamName@8,
/// ParamValue@16, Status@56).  The CAN platform carries a flat JSON object of
/// integer values here (e.g. {"frames":1000,"period_us":2}).
const CFG_OFF_PARAM_VALUE: usize = 16;

/// Extract an unsigned-integer value by key from a config::param_request carrier
/// whose ParamValue is a flat JSON object (the CAN platform's config form).
/// Returns None if the carrier is not a config carrier or the key is absent.
/// Mirrors `fss/c/cfg_json.h`'s `fss_cfg_json_get_u64`.
pub fn config_get_u64(c: &Carrier, key: &str) -> Option<u64> {
    if c.id != FSS_CONFIG_ID {
        return None;
    }
    let data = unsafe { c.data() };
    if data.len() <= CFG_OFF_PARAM_VALUE {
        return None;
    }
    let pv = &data[CFG_OFF_PARAM_VALUE..];
    let end = pv.iter().position(|&b| b == 0).unwrap_or(pv.len());
    let json = std::str::from_utf8(&pv[..end]).ok()?;
    // Find "key" then the following decimal integer.
    let needle = format!("\"{key}\"");
    let after = &json[json.find(&needle)? + needle.len()..];
    let after = after.trim_start();
    let after = after.strip_prefix(':')?.trim_start();
    let digits: String = after.chars().take_while(|c| c.is_ascii_digit()).collect();
    if digits.is_empty() {
        None
    } else {
        digits.parse::<u64>().ok()
    }
}

/// Sync quantum in picoseconds (1 µs) — matches the SystemC binding's global
/// quantum, so a Rust node and an SC node stay within one quantum across a hop.
pub const TIME_QUANTUM_PS: u64 = 1_000_000;

const TIME_UNIT_PS: i32 = 1; // sc_time_unit exponent: Picosecond
const TIME_OPEN_UPPER: u64 = u64::MAX; // time::Upper sentinel = open window (detach)
const TW_OFF_UNIT: usize = 0;
const TW_OFF_LOWER: usize = 8;
const TW_OFF_UPPER: usize = 16;
const TW_SIZE: usize = 24;

/// Convert a (unit, value) tick count to picoseconds.  Absolute fs = value *
/// 1000^unit (per window.jsonnet); ps = fs / 1000.  SC sends unit=PS (1), so this
/// is the identity there; other units are converted for interop.
fn ticks_to_ps(unit: i32, value: u64) -> u64 {
    if unit >= 1 {
        // value * 1000^(unit-1) ps
        let mut v = value as u128;
        for _ in 0..(unit - 1) {
            v = v.saturating_mul(1000);
        }
        v.min(u64::MAX as u128) as u64
    } else {
        // unit 0 = femtoseconds: value/1000 ps
        value / 1000
    }
}

/// A raw `*mut Endpoint` we promise is heap-pinned (stable) and outlives the
/// clock thread (the Node owns it; `fss_destroy` joins the thread first).
struct SendPtr(*mut Endpoint);
unsafe impl Send for SendPtr {}

struct PeerSlot {
    ep: SendPtr,       // for sending OUR window (send installed by transport at bind)
    seen: bool,        // has sent us a real (bounded) window
    last_from_ps: u64, // its last-reported clock (for skew)
    upper_ps: u64,     // its latest Upper in ps (u64::MAX = detached/open); 0 = none yet
    upstream: bool,    // true iff this is the upstream timing peer (tag == "")
}

struct TsState {
    now_ps: u64,
    granted_upper_ps: u64,
    peers: Vec<PeerSlot>,
    max_skew_ps: u64,
    stop: bool,
    thread: Option<JoinHandle<()>>,
    // Wave state (START BARRIER)
    wired: bool,
    downstream_ready: usize,
    upstream_idx: Option<usize>,   // index of "fss/time" peer; None = head
    n_downstream: usize,           // peers that are downstream (must send Elaborated)
    head: bool,                    // fss/sim endpoint has a send installed
    classified: bool,
    sim_ep: SendPtr,               // fss/sim endpoint ptr for head detection
}

struct TsInner {
    name: String,
    quantum_ps: u64,
    bound_ps: u64,        // skew tolerance (FSS_TIMESYNC_BOUND_NS or quantum)
    stop_on_detach: bool, // a peer detach stops us (relay/source teardown policy)
    // Per-quantum model work (a producer's pacing / a relay's drain), invoked once
    // per advanced quantum from the clock loop OFF the state lock with the new
    // `now` (ps).  None for a pure sink (its receive closure does the work).
    on_tick: Mutex<Option<Box<dyn FnMut(u64) + Send>>>,
    st: Mutex<TsState>,
    cv: Condvar,
}

/// A windowed invented clock for a Rust FSS node.  Create one, [`TimeSync::install`]
/// it onto the [`Node`] (adds the `fss/time` peer port(s) and the start hook), and
/// optionally signal it to stop via a [`TsHandle`].  Held by the artefact so its
/// `Drop` stops + joins the clock thread.
pub struct TimeSync {
    inner: Arc<TsInner>,
}

/// A cloneable handle to signal the clock (e.g. a data endpoint that has received
/// everything signals stop, triggering the detach cascade).
#[derive(Clone)]
pub struct TsHandle(Arc<TsInner>);

impl TsHandle {
    /// Stop the clock: it sends an open_window to every peer (detach) and exits.
    pub fn signal_stop(&self) {
        let mut st = self.0.st.lock().unwrap();
        st.stop = true;
        self.0.cv.notify_all();
    }
}

fn read_bound_ps(quantum_ps: u64) -> u64 {
    match std::env::var("FSS_TIMESYNC_BOUND_NS") {
        Ok(s) => s.trim().parse::<u64>().map(|ns| ns * 1000).unwrap_or(quantum_ps),
        Err(_) => quantum_ps,
    }
}

impl TimeSync {
    /// Create a clock named `name` (used in the skew report line).
    pub fn new(name: &str) -> TimeSync {
        let q = TIME_QUANTUM_PS;
        TimeSync {
            inner: Arc::new(TsInner {
                name: name.to_string(),
                quantum_ps: q,
                bound_ps: read_bound_ps(q),
                stop_on_detach: false,
                on_tick: Mutex::new(None),
                st: Mutex::new(TsState {
                    now_ps: 0,
                    // bootstrap: free to run to one quantum before any peer window
                    granted_upper_ps: q,
                    peers: Vec::new(),
                    max_skew_ps: 0,
                    stop: false,
                    thread: None,
                    wired: false,
                    downstream_ready: 0,
                    upstream_idx: None,
                    n_downstream: 0,
                    head: false,
                    classified: false,
                    sim_ep: SendPtr(std::ptr::null_mut()),
                }),
                cv: Condvar::new(),
            }),
        }
    }

    /// If set, a peer DETACHING (open_window) stops this node too — the teardown
    /// cascade for a relay (consumer gone) or source (only sink gone).  A pure
    /// sink leaves this false and stops itself on completion.
    pub fn stop_on_peer_detach(mut self) -> TimeSync {
        Arc::get_mut(&mut self.inner)
            .expect("call before install")
            .stop_on_detach = true;
        self
    }

    /// Register per-quantum model work (a producer's pace+poll, a relay's drain).
    /// `f` is called once per advanced quantum from the clock thread, OFF the state
    /// lock, with the new `now` in ps — so it may itself `send_on` (e.g. a poll
    /// round-trip).  A pure sink omits this (its receive closure does the work).
    pub fn on_tick<F>(self, f: F) -> TimeSync
    where
        F: FnMut(u64) + Send + 'static,
    {
        *self.inner.on_tick.lock().unwrap() = Some(Box::new(f));
        self
    }

    pub fn handle(&self) -> TsHandle {
        TsHandle(self.inner.clone())
    }

    /// Add the timing-peer port(s) (`""` → `fss/time`, `"dev"` → `fss/time/dev`)
    /// and the `fss/sim` control port that drives the upward readiness wave.
    /// Call after the model's own data endpoints are added (endpoint addresses
    /// are stable).
    pub fn install(&self, node: &mut Node, peer_tags: &[&str]) {
        for (i, tag) in peer_tags.iter().enumerate() {
            let name = if tag.is_empty() {
                "fss/time".to_string()
            } else {
                format!("fss/time/{}", tag)
            };
            let inner = self.inner.clone();
            let idx = i;
            let is_upstream = tag.is_empty();
            node.add_endpoint(&name, move |c: &mut Carrier| {
                ts_on_window(&inner, idx, c);
                FSS_SEND_OK
            });
            let ep = node.endpoint_ptr(&name);
            self.inner.st.lock().unwrap().peers.push(PeerSlot {
                ep: SendPtr(ep),
                seen: false,
                last_from_ps: 0,
                upper_ps: 0,
                upstream: is_upstream,
            });
        }
        // Add the fss/sim control port; capture ptr for head detection after add.
        let inner = self.inner.clone();
        node.add_endpoint("fss/sim", move |c: &mut Carrier| {
            let data = unsafe { c.data() };
            if c.id == FSS_SIM_ID && data.len() >= 4 {
                let code = u32::from_le_bytes([data[0], data[1], data[2], data[3]]);
                ts_on_sim(&inner, code);
            }
            FSS_SEND_OK
        });
        // Capture the fss/sim endpoint ptr for head detection (send filled by
        // transport at bind iff this node is the head).
        let sim_ep = node.endpoint_ptr("fss/sim");
        self.inner.st.lock().unwrap().sim_ep = SendPtr(sim_ep);
    }
}

impl Drop for TimeSync {
    fn drop(&mut self) {
        let handle = {
            let mut st = self.inner.st.lock().unwrap();
            st.stop = true;
            self.inner.cv.notify_all();
            st.thread.take()
        };
        if let Some(h) = handle {
            let _ = h.join();
        }
    }
}

/// Inbound on an `fss/time` port: fold peer `idx`'s window into the conjunction.
fn ts_on_window(inner: &Arc<TsInner>, idx: usize, c: &mut Carrier) {
    let data = unsafe { c.data() };
    if c.id != FSS_TIME_ID || data.len() < TW_SIZE {
        return;
    }
    let unit = i32::from_le_bytes(data[TW_OFF_UNIT..TW_OFF_UNIT + 4].try_into().unwrap());
    let lower = u64::from_le_bytes(data[TW_OFF_LOWER..TW_OFF_LOWER + 8].try_into().unwrap());
    let upper = u64::from_le_bytes(data[TW_OFF_UPPER..TW_OFF_UPPER + 8].try_into().unwrap());

    let mut st = inner.st.lock().unwrap();
    let open = upper == TIME_OPEN_UPPER;
    if !open {
        st.peers[idx].seen = true;
        st.peers[idx].last_from_ps = ticks_to_ps(unit, lower);
        st.peers[idx].upper_ps = ticks_to_ps(unit, upper);
    } else {
        st.peers[idx].upper_ps = u64::MAX; // detached: drops out of the min
        if inner.stop_on_detach {
            st.stop = true;
        }
    }
    recompute_granted(&mut st, inner.quantum_ps);
    inner.cv.notify_all();
}

fn recompute_granted(st: &mut TsState, quantum_ps: u64) {
    // granted_upper = min over ALL configured peers (SC "anding": every peer must
    // grant).  A peer caps the clock by:
    //   • seen + bounded upper  → its Upper (normal lockstep);
    //   • detached (Upper=MAX)   → MAX, i.e. drops out of the min;
    //   • UNSEEN (not yet joined)→ the bootstrap ceiling (one quantum of absolute
    //     time): we may take the single step needed to emit our first window, but
    //     MUST NOT advance past it until the peer joins.  This is what stops the
    //     federation from racing ahead of — lapping — a late wall-clock joiner
    //     (e.g. a cross-process initiator started after a connect/settle delay);
    //     without it, the rest of the federation runs to teardown before the
    //     joiner ever delivers a frame (observed: data arriving ~2 ms of sim-time
    //     late, FIFO never drained, device rx=0).
    if st.peers.is_empty() {
        st.granted_upper_ps = st.now_ps + quantum_ps;
        return;
    }
    let mut lo = u64::MAX;
    for p in &st.peers {
        let cap = if p.seen {
            p.upper_ps // real bounded upper, or MAX once it has detached
        } else if p.upper_ps == u64::MAX {
            u64::MAX // detached before ever being seen → drops out
        } else {
            quantum_ps // unseen & live → hold at the bootstrap ceiling
        };
        if cap < lo {
            lo = cap;
        }
    }
    st.granted_upper_ps = lo;
}

/// The clock thread: advance `now` toward granted_upper in quantum steps, sending
/// our window after each step; block at the bound; on stop send open_window +
/// report skew.
fn ts_clock_loop(inner: Arc<TsInner>) {
    let q = inner.quantum_ps;
    // Announce Elaborated UP (replaces the old ts_confirm_peers first-window retry).
    ts_send_elaborated_up(&inner);
    loop {
        let now = {
            let mut st = inner.st.lock().unwrap();
            // Wait for a grant beyond `now`.  The channels are confirmed live, so a
            // plain wait suffices: the peer's window WILL arrive and broadcast cv.
            while !st.stop && st.granted_upper_ps <= st.now_ps {
                st = inner.cv.wait(st).unwrap();
            }
            if st.stop {
                break;
            }
            let next = (st.now_ps + q).min(st.granted_upper_ps);
            st.now_ps = next;
            // skew: gap to each active peer's last-known clock
            let mut worst = st.max_skew_ps;
            for p in &st.peers {
                if p.seen && p.upper_ps != u64::MAX {
                    let gap = next.abs_diff(p.last_from_ps);
                    if gap > worst {
                        worst = gap;
                    }
                }
            }
            st.max_skew_ps = worst;
            next
        };
        // Per-quantum model work (off the state lock; may send_on).
        if let Some(cb) = inner.on_tick.lock().unwrap().as_mut() {
            cb(now);
        }
        ts_send_window_all(&inner, now, now + q);
    }
    // Stopped: release every peer with an open_window, then report.
    {
        let st = inner.st.lock().unwrap();
        let now = st.now_ps;
        drop(st);
        ts_send_open_all(&inner, now);
    }
    ts_report(&inner);
}

fn ts_pack_window(buf: &mut [u8; TW_SIZE], lower_ps: u64, upper: u64) {
    buf[TW_OFF_UNIT..TW_OFF_UNIT + 4].copy_from_slice(&TIME_UNIT_PS.to_le_bytes());
    buf[4..8].copy_from_slice(&0u32.to_le_bytes());
    buf[TW_OFF_LOWER..TW_OFF_LOWER + 8].copy_from_slice(&lower_ps.to_le_bytes());
    buf[TW_OFF_UPPER..TW_OFF_UPPER + 8].copy_from_slice(&upper.to_le_bytes());
}

fn ts_send_one(ep: *mut Endpoint, buf: &mut [u8; TW_SIZE]) -> c_int {
    let mut c = Carrier {
        id: FSS_TIME_ID,
        data_ptr: buf.as_mut_ptr() as *mut c_void,
        data_size: TW_SIZE as u64,
        meta_ptr: std::ptr::null_mut(),
        meta_size: 0,
    };
    unsafe { send_on(ep, &mut c) }
}

/// Classify chain role once, when wired.  Head iff fss/sim endpoint has a send
/// installed (the orchestrator installs it only on the head).  Called under st lock.
fn ts_classify_locked(st: &mut TsState) {
    if st.classified { return; }
    let sim_ep = st.sim_ep.0;
    let head = unsafe { !sim_ep.is_null() && (*sim_ep).send.is_some() };
    st.head = head;
    st.upstream_idx = None;
    st.n_downstream = 0;
    for (i, p) in st.peers.iter().enumerate() {
        if !head && p.upstream {
            st.upstream_idx = Some(i);    // upstream: the "fss/time" peer
        } else {
            st.n_downstream += 1;         // downstream toward sink
        }
    }
    st.classified = true;
}

/// Dispatch a sim::event received on fss/sim.
fn ts_on_sim(inner: &Arc<TsInner>, code: u32) {
    match code {
        SIM_BOUND | SIM_STARTED => {
            // "you are wired" — classify then arm the start gate
            {
                let mut st = inner.st.lock().unwrap();
                ts_classify_locked(&mut st);
                st.wired = true;
            }
            ts_try_start(inner);
        }
        SIM_ELABORATED => {
            // a downstream peer is running
            {
                let mut st = inner.st.lock().unwrap();
                st.downstream_ready += 1;
            }
            ts_try_start(inner);
        }
        SIM_STOPPED => {
            let mut st = inner.st.lock().unwrap();
            st.stop = true;
            inner.cv.notify_all();
        }
        _ => {}
    }
}

/// Try-start gate: spawn the clock if wired AND all downstream peers ready.
fn ts_try_start(inner: &Arc<TsInner>) {
    let mut st = inner.st.lock().unwrap();
    if st.thread.is_some() || st.stop {
        return;
    }
    if st.wired && st.downstream_ready >= st.n_downstream {
        let ci = inner.clone();
        st.thread = Some(std::thread::spawn(move || ts_clock_loop(ci)));
    }
}

/// Send a sim::event carrier UP the chain: on the fss/sim endpoint if head,
/// otherwise on the upstream "fss/time" peer endpoint.
/// Retry until FSS_SEND_OK (readiness handshake — NOT a data window).
fn ts_send_elaborated_up(inner: &Arc<TsInner>) {
    // Choose the upstream endpoint pointer.
    let ep: *mut Endpoint = {
        let st = inner.st.lock().unwrap();
        if st.head {
            st.sim_ep.0
        } else {
            match st.upstream_idx {
                Some(i) => st.peers[i].ep.0,
                None    => return, // no upstream and not head — nothing to send
            }
        }
    };
    if ep.is_null() { return; }
    // Build sim::event carrier {event_code = SIM_ELABORATED (1) LE @0}.
    let mut buf = [0u8; 4];
    buf[0..4].copy_from_slice(&SIM_ELABORATED.to_le_bytes());
    let mut c = Carrier {
        id: FSS_SIM_ID,
        data_ptr: buf.as_mut_ptr() as *mut c_void,
        data_size: 4,
        meta_ptr: std::ptr::null_mut(),
        meta_size: 0,
    };
    // Retry until delivered — the upstream won't send us a window until we do.
    loop {
        if unsafe { send_on(ep, &mut c) } == FSS_SEND_OK { break; }
        if inner.st.lock().unwrap().stop { return; }
        std::thread::sleep(std::time::Duration::from_millis(2));
    }
}

fn ts_send_window_all(inner: &Arc<TsInner>, lower_ps: u64, upper_ps: u64) {
    // Collect the peer ptrs under the lock, send outside it.
    let ptrs: Vec<*mut Endpoint> = {
        let st = inner.st.lock().unwrap();
        st.peers.iter().map(|p| p.ep.0).collect()
    };
    let mut buf = [0u8; TW_SIZE];
    ts_pack_window(&mut buf, lower_ps, upper_ps);
    for p in ptrs {
        ts_send_one(p, &mut buf);
    }
}

fn ts_send_open_all(inner: &Arc<TsInner>, now_ps: u64) {
    let ptrs: Vec<*mut Endpoint> = {
        let st = inner.st.lock().unwrap();
        st.peers.iter().map(|p| p.ep.0).collect()
    };
    let mut buf = [0u8; TW_SIZE];
    ts_pack_window(&mut buf, now_ps, TIME_OPEN_UPPER);
    for p in ptrs {
        ts_send_one(p, &mut buf);
    }
}

fn ts_report(inner: &Arc<TsInner>) {
    let st = inner.st.lock().unwrap();
    let any = st.peers.iter().any(|p| p.seen);
    if !any {
        return;
    }
    let gap_ns = st.max_skew_ps as f64 / 1000.0;
    let bound_ns = inner.bound_ps as f64 / 1000.0;
    let verdict = if st.max_skew_ps <= inner.bound_ps { "PASS" } else { "FAIL" };
    println!(
        "FSS TIMESYNC {}: max_clock_gap={} ns bound={} ns {}",
        inner.name, gap_ns, bound_ns, verdict
    );
    use std::io::Write;
    let _ = std::io::stdout().flush();
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::AtomicU32;

    // The ABI layout must match the C headers exactly (64-bit).
    #[test]
    fn abi_layout() {
        assert_eq!(std::mem::size_of::<Carrier>(), 40);
        assert_eq!(std::mem::size_of::<Endpoint>(), 32);
        // Option<extern "C" fn> must be pointer-sized (null-niche = None).
        assert_eq!(std::mem::size_of::<Option<CarrierFn>>(), std::mem::size_of::<*const c_void>());
    }

    // Validate the endpoint trampoline dispatches to the Rust handler and that
    // the handler mutates the carrier's data region in place — the mechanics an
    // artefact relies on. (Interop with a real transport is proven by the
    // examples; this only exercises the binding's own glue.)
    #[test]
    fn endpoint_receive_dispatches_and_mutates() {
        let mut node = Node::new();
        node.add_endpoint("in", |c: &mut Carrier| {
            let d = unsafe { c.data_mut() };
            for b in d.iter_mut() {
                *b = b.wrapping_mul(2);
            }
            FSS_SEND_OK
        });

        let ep = node.endpoint_ptr("in");
        assert!(!ep.is_null());
        assert!(node.endpoint_ptr("missing").is_null());

        let mut buf: [u8; 4] = [1, 2, 3, 4];
        let mut c = Carrier {
            id: 0,
            data_ptr: buf.as_mut_ptr() as *mut c_void,
            data_size: 4,
            meta_ptr: std::ptr::null_mut(),
            meta_size: 0,
        };

        // Invoke exactly as a transport would: ep.receive(ep.self, &c).
        unsafe {
            let e = &*ep;
            let recv = e.receive.expect("receive installed");
            assert_eq!(recv(e.self_, &mut c), FSS_SEND_OK);
        }
        assert_eq!(buf, [2, 4, 6, 8]);
    }

    // A recording sink: counts carriers and remembers data[0].  Used to stand in
    // for the downstream peer a transport would bind to an outbound endpoint.
    static SINK_COUNT: AtomicU32 = AtomicU32::new(0);
    static SINK_LAST_B0: AtomicU32 = AtomicU32::new(0);
    unsafe extern "C" fn recording_sink(_self: *mut c_void, c: *mut Carrier) -> c_int {
        let d = (*c).data();
        if !d.is_empty() {
            SINK_LAST_B0.store(d[0] as u32, std::sync::atomic::Ordering::SeqCst);
        }
        SINK_COUNT.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
        FSS_SEND_OK
    }

    // Exercise the outbound + start-hook glue an initiator relies on: an outbound
    // endpoint, a start hook that sends N carriers on it, and the fss/sim port
    // that fires the hook on Started.  (Real transport interop is in examples;
    // this binds the outbound's send to a local sink, as a transport would.)
    #[test]
    fn outbound_start_hook_emits_on_started() {
        let mut node = Node::new();
        node.add_outbound("socket");
        let socket = node.endpoint_ptr("socket");
        assert!(!socket.is_null());

        // The start hook captures the outbound endpoint pointer and emits 16
        // carriers whose data[0] cycles 0..15 — the initiator's "send N on start".
        node.on_start(move || {
            for i in 0u8..16 {
                let mut buf = [0u8; 4];
                buf[0] = i;
                let mut c = Carrier {
                    id: 0,
                    data_ptr: buf.as_mut_ptr() as *mut c_void,
                    data_size: 4,
                    meta_ptr: std::ptr::null_mut(),
                    meta_size: 0,
                };
                unsafe {
                    send_on(socket, &mut c);
                }
            }
        });

        // Before bind: send is unbound, so the hook's sends are no-ops.
        SINK_COUNT.store(0, std::sync::atomic::Ordering::SeqCst);

        // The transport installs send/send_ctx at bind — simulate it.
        unsafe {
            (*socket).send = Some(recording_sink);
            (*socket).send_ctx = std::ptr::null_mut();
        }

        // Fire Started on fss/sim exactly as the host would.
        let sim = node.endpoint_ptr("fss/sim");
        assert!(!sim.is_null());
        let mut code = SIM_STARTED.to_le_bytes();
        let mut ev = Carrier {
            id: 0,
            data_ptr: code.as_mut_ptr() as *mut c_void,
            data_size: 4,
            meta_ptr: std::ptr::null_mut(),
            meta_size: 0,
        };
        unsafe {
            let e = &*sim;
            let recv = e.receive.expect("fss/sim receive installed");
            assert_eq!(recv(e.self_, &mut ev), FSS_SEND_OK);
        }

        assert_eq!(SINK_COUNT.load(std::sync::atomic::Ordering::SeqCst), 16);
        assert_eq!(SINK_LAST_B0.load(std::sync::atomic::Ordering::SeqCst), 15);

        // A non-Started code must NOT fire the hook.
        SINK_COUNT.store(0, std::sync::atomic::Ordering::SeqCst);
        let mut other = 0u32.to_le_bytes(); // Bound
        let mut ev2 = Carrier {
            id: 0,
            data_ptr: other.as_mut_ptr() as *mut c_void,
            data_size: 4,
            meta_ptr: std::ptr::null_mut(),
            meta_size: 0,
        };
        unsafe {
            let e = &*sim;
            (e.receive.unwrap())(e.self_, &mut ev2);
        }
        assert_eq!(SINK_COUNT.load(std::sync::atomic::Ordering::SeqCst), 0);
    }
}
