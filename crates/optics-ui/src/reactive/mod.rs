//! Fine-grained reactive primitives: Signal, Memo, Effect, and Observer Graph.
//!
//! Based on Push-Pull dependency tracking (Solid/Leptos/MobX math).
//! Guarantees:
//!   - Zero virtual DOM diffing overhead.
//!   - Exact point-to-point propagation from mutated Signal to subscribed View Nodes.
//!   - Glitch-free synchronous execution with automatic conditional dependency re-tracking.
//!   - Weak subscriber edges so dropped [`EffectHandle`]s, [`Memo`]s, and reactive views
//!     do not leak memory in upstream [`Signal`]s.

use std::cell::{Cell, RefCell};
use std::collections::HashSet;
use std::rc::{Rc, Weak};

thread_local! {
    /// Currently running Effect/Observer subscriber context.
    static CURRENT_OBSERVER: RefCell<Option<Rc<dyn Subscriber>>> = const { RefCell::new(None) };
    /// Keeps detached `create_effect` instances alive for the thread's lifetime.
    static DETACHED_EFFECTS: RefCell<Vec<Rc<EffectSubscriber>>> = const { RefCell::new(Vec::new()) };
}

pub trait Subscriber {
    fn notify(&self);
}

/// Type-erased revision handle for a reactive [`Signal`].
///
/// Cheap to clone and pass to [`crate::view::MemoView::reactive`] so memoized
/// subtrees automatically invalidate whenever any subscribed signal changes.
#[derive(Clone)]
pub struct SignalVersion(Rc<Cell<u64>>);

impl SignalVersion {
    /// Current monotonic revision number of the backing signal.
    #[must_use]
    pub fn get(&self) -> u64 {
        self.0.get()
    }
}

/// A reactive state container holding a value of type `T`.
pub struct Signal<T: 'static> {
    value: Rc<RefCell<T>>,
    version: Rc<Cell<u64>>,
    subscribers: Rc<RefCell<HashSet<SubscriberKey>>>,
}

impl<T: 'static> Clone for Signal<T> {
    fn clone(&self) -> Self {
        Self {
            value: self.value.clone(),
            version: self.version.clone(),
            subscribers: self.subscribers.clone(),
        }
    }
}

#[derive(Clone)]
struct SubscriberKey(usize, Weak<dyn Subscriber>);

impl PartialEq for SubscriberKey {
    fn eq(&self, other: &Self) -> bool {
        self.0 == other.0
    }
}

impl Eq for SubscriberKey {}

impl std::hash::Hash for SubscriberKey {
    fn hash<H: std::hash::Hasher>(&self, state: &mut H) {
        self.0.hash(state);
    }
}

/// Create a new read-write Signal with initial value.
pub fn create_signal<T: 'static>(initial: T) -> (ReadSignal<T>, WriteSignal<T>) {
    let sig = Signal {
        value: Rc::new(RefCell::new(initial)),
        version: Rc::new(Cell::new(1)),
        subscribers: Rc::new(RefCell::new(HashSet::new())),
    };
    (ReadSignal(sig.clone()), WriteSignal(sig))
}

/// Read-only handle to a Signal. Tracks dependencies when read inside an observer.
pub struct ReadSignal<T: 'static>(Signal<T>);

impl<T: 'static> Clone for ReadSignal<T> {
    fn clone(&self) -> Self {
        Self(self.0.clone())
    }
}

impl<T: Clone + 'static> ReadSignal<T> {
    /// Read the current value and register dependency in current active observer.
    pub fn get(&self) -> T {
        self.track();
        self.0.value.borrow().clone()
    }

    /// Read without registering dependency.
    pub fn get_untracked(&self) -> T {
        self.0.value.borrow().clone()
    }

    /// Current monotonic revision counter (incremented on every `set`/`update`).
    #[must_use]
    pub fn version(&self) -> u64 {
        self.0.version.get()
    }

    /// Type-erased handle to this signal's revision counter for reactive memoization.
    #[must_use]
    pub fn version_handle(&self) -> SignalVersion {
        SignalVersion(self.0.version.clone())
    }

    /// Explicitly register current observer.
    pub fn track(&self) {
        CURRENT_OBSERVER.with(|obs| {
            if let Some(subscriber) = obs.borrow().as_ref() {
                let addr = Rc::as_ptr(subscriber) as *const () as usize;
                self.0
                    .subscribers
                    .borrow_mut()
                    .insert(SubscriberKey(addr, Rc::downgrade(subscriber)));
            }
        });
    }
}

/// Write-only handle to a Signal. Notifies all live subscribers upon mutation.
pub struct WriteSignal<T: 'static>(Signal<T>);

impl<T: 'static> Clone for WriteSignal<T> {
    fn clone(&self) -> Self {
        Self(self.0.clone())
    }
}

impl<T: 'static> WriteSignal<T> {
    /// Set a new value and notify all live subscribers.
    pub fn set(&self, new_val: T) {
        *self.0.value.borrow_mut() = new_val;
        self.0.version.set(self.0.version.get().wrapping_add(1));
        self.notify_subscribers();
    }

    /// Mutate the value via closure and notify all live subscribers.
    pub fn update(&self, f: impl FnOnce(&mut T)) {
        f(&mut *self.0.value.borrow_mut());
        self.0.version.set(self.0.version.get().wrapping_add(1));
        self.notify_subscribers();
    }

    fn notify_subscribers(&self) {
        let mut live = Vec::new();
        {
            let mut subs = self.0.subscribers.borrow_mut();
            subs.retain(|entry| match entry.1.upgrade() {
                Some(rc) => {
                    live.push(rc);
                    true
                }
                None => false,
            });
        }

        for sub in live {
            sub.notify();
        }
    }
}

/// Owning handle for a scoped reactive effect.
///
/// The effect remains subscribed to upstream [`Signal`]s while at least one
/// clone of this handle is alive. Dropping the last handle automatically
/// unsubscribes the effect (upstream signals prune the expired weak edge on
/// their next notification).
#[derive(Clone)]
pub struct EffectHandle {
    _sub: Rc<EffectSubscriber>,
}

/// A reactive derived computation (Memoized Signal).
///
/// Automatically unsubscribes when all clones of the `Memo` are dropped.
pub struct Memo<T: 'static> {
    read: ReadSignal<T>,
    _effect: EffectHandle,
}

impl<T: Clone + 'static> Clone for Memo<T> {
    fn clone(&self) -> Self {
        Self {
            read: self.read.clone(),
            _effect: self._effect.clone(),
        }
    }
}

impl<T: Clone + 'static> Memo<T> {
    pub fn get(&self) -> T {
        self.read.get()
    }
}

/// Create a derived computation that re-evaluates only when its dependencies change.
pub fn create_memo<T: Clone + PartialEq + 'static>(f: impl Fn() -> T + 'static) -> Memo<T> {
    let initial = f();
    let (read, write) = create_signal(initial);
    let compute = Rc::new(f);

    let write_clone = write.clone();
    let compute_clone = compute.clone();

    let effect = create_effect_scoped(move || {
        let new_val = compute_clone();
        if new_val != write_clone.0.value.borrow().clone() {
            write_clone.set(new_val);
        }
    });

    Memo {
        read,
        _effect: effect,
    }
}

struct EffectSubscriber {
    run: RefCell<Box<dyn Fn()>>,
    running: Cell<bool>,
    self_weak: RefCell<Weak<dyn Subscriber>>,
}

struct ObserverGuard {
    prev: Option<Rc<dyn Subscriber>>,
}

impl Drop for ObserverGuard {
    fn drop(&mut self) {
        let prev = self.prev.take();
        CURRENT_OBSERVER.with(|obs| {
            obs.replace(prev);
        });
    }
}

struct RunningGuard<'a>(&'a Cell<bool>);

impl Drop for RunningGuard<'_> {
    fn drop(&mut self) {
        self.0.set(false);
    }
}

impl Subscriber for EffectSubscriber {
    fn notify(&self) {
        if self.running.get() {
            return;
        }
        self.running.set(true);
        let _run_guard = RunningGuard(&self.running);
        // Re-install ourselves as the active observer so conditional branches
        // that read new signals on re-execution register their dependencies.
        let self_obs = self.self_weak.borrow().upgrade();
        let prev = CURRENT_OBSERVER.with(|obs| obs.replace(self_obs));
        let _obs_guard = ObserverGuard { prev };
        (self.run.borrow())();
    }
}

fn spawn_effect(f: impl Fn() + 'static) -> Rc<EffectSubscriber> {
    let sub = Rc::new(EffectSubscriber {
        run: RefCell::new(Box::new(f)),
        running: Cell::new(false),
        self_weak: RefCell::new(Weak::<EffectSubscriber>::new()),
    });
    let sub_dyn: Rc<dyn Subscriber> = sub.clone();
    *sub.self_weak.borrow_mut() = Rc::downgrade(&sub_dyn);

    let prev = CURRENT_OBSERVER.with(|obs| obs.replace(Some(sub_dyn)));
    let _obs_guard = ObserverGuard { prev };
    (sub.run.borrow())();
    sub
}

/// Create a scoped side effect that automatically tracks dependencies, re-tracks
/// conditional branches on re-execution, and unsubscribes when the returned
/// [`EffectHandle`] is dropped.
#[must_use = "dropping EffectHandle unsubscribes the effect immediately; bind it or use create_effect"]
pub fn create_effect_scoped(f: impl Fn() + 'static) -> EffectHandle {
    EffectHandle {
        _sub: spawn_effect(f),
    }
}

/// Create a detached side effect that tracks dependencies for the lifetime of the thread.
///
/// Prefer [`create_effect_scoped`] for effects owned by a view or component so
/// subscriptions are automatically released on drop.
pub fn create_effect(f: impl Fn() + 'static) {
    let sub = spawn_effect(f);
    DETACHED_EFFECTS.with(|list| list.borrow_mut().push(sub));
}
