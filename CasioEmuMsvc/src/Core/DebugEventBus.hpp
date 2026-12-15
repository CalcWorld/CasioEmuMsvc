#pragma once
#include "DebugEvents.hpp"
#include <atomic>
#include <list>
#include <memory>
#include <mutex>
#include <utility>

namespace casioemu {

// Core events belong to an Emulator, not a render window or a browser connection.
// Subscribers run on the thread invoking Emit. Commands that touch the machine
// must hold Emulator::access_mx or run on the native worker between CPU batches.
class DebugConnection {
	std::function<void()> disconnect;
public:
	DebugConnection() = default;
	explicit DebugConnection(std::function<void()> f) : disconnect(std::move(f)) {}
	DebugConnection(const DebugConnection&) = delete;
	DebugConnection& operator=(const DebugConnection&) = delete;
	DebugConnection(DebugConnection&& other) noexcept : disconnect(std::exchange(other.disconnect, {})) {}
	DebugConnection& operator=(DebugConnection&& other) noexcept {
		if (this != &other) { Reset(); disconnect = std::exchange(other.disconnect, {}); }
		return *this;
	}
	~DebugConnection() { Reset(); }
	void Reset() {
		if (auto f = std::exchange(disconnect, {})) f();
	}
};

template<class... Args> class DebugSignal {
	using Callback = std::function<void(Args...)>;
	struct Slot { std::uint64_t id; Callback callback; bool active = true; };
	struct State {
		std::recursive_mutex mutex;
		std::list<Slot> slots;
		std::atomic<unsigned> count{0};
		std::uint64_t last_id = 0;
		unsigned dispatches = 0;
		void Prune() { slots.remove_if([](const Slot& s) { return !s.active; }); }
		void Remove(std::uint64_t id) {
			const std::lock_guard lock(mutex);
			for (auto& slot : slots) {
				if (slot.id != id || !slot.active) continue;
				slot.active = false;
				count.fetch_sub(1, std::memory_order_release);
				break;
			}
			if (!dispatches) Prune();
		}
	};
	std::shared_ptr<State> state = std::make_shared<State>();

	std::uint64_t Add(Callback cb) {
		const std::lock_guard lock(state->mutex);
		const auto id = ++state->last_id;
		state->slots.push_back({id, std::move(cb)});
		state->count.fetch_add(1, std::memory_order_release);
		return id;
	}
public:
	DebugSignal() = default;
	DebugSignal(const DebugSignal&) = delete;
	DebugSignal& operator=(const DebugSignal&) = delete;

	[[nodiscard]] DebugConnection Subscribe(Callback cb) {
		const auto id = Add(std::move(cb));
		return DebugConnection([weak = std::weak_ptr<State>(state), id] {
			if (auto s = weak.lock()) s->Remove(id);
		});
	}
	// The v2 desktop plugin API registers permanent handlers (there is no
	// unregister ABI). They last only as long as this Emulator.
	void ConnectForEmulator(Callback cb) { Add(std::move(cb)); }
	bool HasSubscribers() const { return state->count.load(std::memory_order_acquire) != 0; }
	void Emit(Args... args) {
		if (!HasSubscribers()) return; // common case, including headless without a debugger
		auto s = state;
		const std::lock_guard lock(s->mutex);
		struct Dispatch {
			State& s;
			explicit Dispatch(State& s) : s(s) { ++s.dispatches; }
			~Dispatch() { if (--s.dispatches == 0) s.Prune(); }
		} lease(*s);
		const auto cutoff = s->last_id;
		for (auto& slot : s->slots) {
			if (slot.id > cutoff) break;
			if (slot.active) slot.callback(args...);
		}
	}
};

struct DebugEventBus {
	DebugSignal<CPU&, InstructionEventArgs&> instruction;
	DebugSignal<CPU&, const FunctionEventArgs&> call, returned;
	DebugSignal<MMU&, MemoryEventArgs&> read, write;
	DebugSignal<Chipset&, InterruptEventArgs&> breakpoint, interrupt, eps_interrupt;
	DebugSignal<Chipset&> reset;
	DebugSignal<InstructionEventArgs&> eps_instruction;
	DebugSignal<MemoryEventArgs&> eps_read, eps_write;
	DebugSignal<const EpsFunctionEventArgs&> eps_call, eps_returned;
	DebugSignal<const StandaloneFunctionEventArgs&> t4x_call, t4x_returned;
	DebugSignal<> rom_changed, state_restored;
};

} // namespace casioemu
