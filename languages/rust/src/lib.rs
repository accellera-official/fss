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

/// `sim::EventCode::Started` (atoms/sim/EventCode.libsonnet default_encoding) at
/// byte 0 of a sim::event carrier. The standard `fss/sim` control port fires a
/// model's start hook when it receives this code.
pub const SIM_STARTED: u32 = 2;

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
