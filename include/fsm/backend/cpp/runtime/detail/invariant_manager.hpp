#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#if !defined(FSMC_FREESTANDING)
#include <functional>
#endif
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

#include "fsm/backend/cpp/runtime/traits/lifecycle_traits.hpp"
#include "fsm/backend/cpp/runtime/traits/observer_traits.hpp"
#include "fsm/backend/cpp/runtime/traits/reflection.hpp"
#include "fsm/backend/cpp/runtime/traits/type_list.hpp"

namespace fsm {

namespace detail {

template <typename S>
struct state_or_ancestor_has_time_invariant {
    static constexpr bool check() noexcept {
        if constexpr (has_time_invariant_v<S>) {
            return true;
        } else if constexpr (has_parent_type<S>::value) {
            return state_or_ancestor_has_time_invariant<typename S::parent_type>::value;
        } else {
            return false;
        }
    }
    static constexpr bool value = check();
};

template <typename StateList>
struct any_state_has_time_invariant : std::false_type {};

template <typename... States>
struct any_state_has_time_invariant<type_list<States...>>
    : std::bool_constant<(state_or_ancestor_has_time_invariant<States>::value || ...)> {};

template <typename Table, typename = void>
struct table_has_time_invariants : std::false_type {};

template <typename Table>
struct table_has_time_invariants<Table, std::void_t<typename Table::states>>
    : any_state_has_time_invariant<typename Table::states> {};

template <typename Table>
inline constexpr bool table_has_time_invariants_v = table_has_time_invariants<Table>::value;

template <typename Table, bool HasInvariants = table_has_time_invariants_v<Table>>
class invariant_manager;

// Active invariant manager when at least one state (or composite ancestor) declares time invariant / permanence bound
template <typename Table>
class invariant_manager<Table, true> {
  public:
    using violation_fn_ptr = void (*)(const invariant_violation_info&);
    using violation_ctx_fn_ptr = void (*)(void*, const invariant_violation_info&);

    void reset() noexcept {
        residence_time_ms_ = 0;
        ancestor_count_ = 0;
        last_violation_.reset();
    }

    void advance_time(std::uint64_t delta_ms) noexcept { residence_time_ms_ += delta_ms; }

    template <typename CurrentStateVariant>
    void advance_time(std::uint64_t delta_ms, const CurrentStateVariant& state_var) noexcept {
        residence_time_ms_ += delta_ms;
        std::visit(
            [this, delta_ms](const auto& st) {
                (void)this;
                (void)delta_ms;
                using S = std::decay_t<decltype(st)>;
                if constexpr (has_parent_type<S>::value) {
                    advance_ancestor_chain<typename S::parent_type>(delta_ms);
                }
            },
            state_var);
    }

    template <typename S, typename = void>
    struct is_ortho_product : std::false_type {};

    template <typename S>
    struct is_ortho_product<S, std::void_t<decltype(S::is_orthogonal_product)>>
        : std::bool_constant<S::is_orthogonal_product> {};

    template <typename A, typename B>
    static constexpr bool preserves_ortho_invariant() noexcept {
        if constexpr (is_ortho_product<A>::value && is_ortho_product<B>::value && has_parent_type<A>::value &&
                      has_parent_type<B>::value && has_time_invariant_v<A> && has_time_invariant_v<B>) {
            return std::is_same_v<typename A::parent_type, typename B::parent_type> &&
                   (state_max_stay_ms_v<A> == state_max_stay_ms_v<B>);
        } else {
            return false;
        }
    }

    template <typename CurrentSrc, typename TransSrc, typename TransDst, bool IsLocal>
    void on_transition() noexcept {
        if constexpr (!preserves_ortho_invariant<CurrentSrc, TransDst>()) {
            residence_time_ms_ = 0;
        }
        if constexpr (has_parent_type<CurrentSrc>::value) {
            clear_exited_ancestors<typename CurrentSrc::parent_type, TransSrc, TransDst, IsLocal>();
        }
        if constexpr (has_parent_type<TransDst>::value) {
            init_entered_ancestors<typename TransDst::parent_type, TransSrc, TransDst, IsLocal>();
        }
        last_violation_.reset();
    }

    void set_residence_time(std::uint64_t ms) noexcept { residence_time_ms_ = ms; }

    [[nodiscard]] std::uint64_t state_residence_time() const noexcept { return residence_time_ms_; }

    [[nodiscard]] bool has_invariant_violation() const noexcept { return last_violation_.has_value(); }

    [[nodiscard]] bool is_invariant_satisfied() const noexcept { return !last_violation_.has_value(); }

    [[nodiscard]] const std::optional<invariant_violation_info>& last_invariant_violation() const noexcept {
        return last_violation_;
    }

    void clear_invariant_violation() noexcept { last_violation_.reset(); }

    template <typename CurrentStateVariant>
    void restore_violation(const CurrentStateVariant& state_var) noexcept {
        std::visit(
            [this](const auto& st) {
                using S = std::decay_t<decltype(st)>;
                if constexpr (has_time_invariant_v<S>) {
                    last_violation_ =
                        invariant_violation_info{::fsm::get_state_name(st), residence_time_ms_, state_max_stay_ms_v<S>};
                } else if constexpr (has_parent_type<S>::value) {
                    if (!restore_ancestor_violation<typename S::parent_type>()) {
                        last_violation_ = invariant_violation_info{::fsm::get_state_name(st), residence_time_ms_, 0};
                    }
                } else {
                    last_violation_ = invariant_violation_info{::fsm::get_state_name(st), residence_time_ms_, 0};
                }
            },
            state_var);
    }

#if !defined(FSMC_FREESTANDING)
    void set_invariant_violation_handler(std::function<void(const invariant_violation_info&)> handler) {
        violation_fn_ = nullptr;
        violation_ctx_fn_ = nullptr;
        violation_ctx_ = nullptr;
        violation_handler_ = std::move(handler);
    }
#endif

    void set_violation_handler(violation_fn_ptr fn) noexcept {
        violation_fn_ = fn;
        violation_ctx_fn_ = nullptr;
        violation_ctx_ = nullptr;
#if !defined(FSMC_FREESTANDING)
        violation_handler_ = nullptr;
#endif
    }

    void set_invariant_violation_handler(violation_fn_ptr fn) noexcept { set_violation_handler(fn); }

    void set_invariant_violation_handler(violation_ctx_fn_ptr fn, void* ctx) noexcept {
        violation_fn_ = nullptr;
        violation_ctx_fn_ = fn;
        violation_ctx_ = ctx;
#if !defined(FSMC_FREESTANDING)
        violation_handler_ = nullptr;
#endif
    }

    template <typename Callable, std::enable_if_t<std::is_convertible_v<Callable, violation_fn_ptr> &&
                                                      !std::is_same_v<std::decay_t<Callable>, violation_fn_ptr>,
                                                  int> = 0>
    void set_invariant_violation_handler(Callable&& handler) noexcept {
        set_violation_handler(static_cast<violation_fn_ptr>(std::forward<Callable>(handler)));
    }

    template <typename CurrentStateVariant>
    bool check_invariants(const CurrentStateVariant& state_var) {
        return std::visit(
            [this](const auto& st) {
                using S = std::decay_t<decltype(st)>;
                if constexpr (has_time_invariant_v<S>) {
                    if (residence_time_ms_ > state_max_stay_ms_v<S>) {
                        report_violation(::fsm::get_state_name(st), residence_time_ms_, state_max_stay_ms_v<S>);
                        return false;
                    }
                }
                if constexpr (has_parent_type<S>::value) {
                    if (!check_ancestor_invariants<typename S::parent_type>()) {
                        return false;
                    }
                }
                last_violation_.reset();
                return true;
            },
            state_var);
    }

    [[nodiscard]] bool has_ancestor_entries() const noexcept { return ancestor_count_ > 0U; }

    [[nodiscard]] std::size_t serialized_ancestors_size() const noexcept {
        if (ancestor_count_ == 0U) {
            return 0U;
        }
        std::size_t sz = sizeof(std::uint16_t);
        for (std::size_t i = 0; i < ancestor_count_; ++i) {
            sz += sizeof(std::uint16_t) + ancestor_entries_[i].name.size() + sizeof(std::uint64_t);
        }
        return sz;
    }

    std::size_t serialize_ancestors(std::uint8_t* dest) const noexcept {
        if (ancestor_count_ == 0U) {
            return 0U;
        }
        std::uint8_t* curr = dest;
        const auto cnt = static_cast<std::uint16_t>(ancestor_count_);
        std::memcpy(curr, &cnt, sizeof(cnt));
        curr += sizeof(cnt);
        for (std::size_t i = 0; i < ancestor_count_; ++i) {
            const auto& e = ancestor_entries_[i];
            const auto nlen = static_cast<std::uint16_t>(e.name.size());
            std::memcpy(curr, &nlen, sizeof(nlen));
            curr += sizeof(nlen);
            if (nlen > 0U) {
                std::memcpy(curr, e.name.data(), nlen);
                curr += nlen;
            }
            std::memcpy(curr, &e.elapsed_ms, sizeof(e.elapsed_ms));
            curr += sizeof(e.elapsed_ms);
        }
        return static_cast<std::size_t>(curr - dest);
    }

    template <typename Resolver>
    bool validate_ancestors(const std::uint8_t*& curr, const std::uint8_t* end,
                            Resolver&& resolve_name) const noexcept {
        if (static_cast<std::size_t>(end - curr) < sizeof(std::uint16_t)) {
            return false;
        }
        std::uint16_t cnt = 0;
        std::memcpy(&cnt, curr, sizeof(cnt));
        curr += sizeof(cnt);
        if (cnt > kMaxTrackedAncestors) {
            return false;
        }
        for (std::uint16_t i = 0; i < cnt; ++i) {
            if (static_cast<std::size_t>(end - curr) < sizeof(std::uint16_t)) {
                return false;
            }
            std::uint16_t nlen = 0;
            std::memcpy(&nlen, curr, sizeof(nlen));
            curr += sizeof(nlen);
            if (static_cast<std::size_t>(end - curr) < static_cast<std::size_t>(nlen) + sizeof(std::uint64_t)) {
                return false;
            }
            std::string_view sv(static_cast<const char*>(static_cast<const void*>(curr)), nlen);
            if (!resolve_name(sv).has_value()) {
                return false;
            }
            curr += nlen + sizeof(std::uint64_t);
        }
        return true;
    }

    template <typename Resolver>
    void deserialize_ancestors(const std::uint8_t*& curr, Resolver&& resolve_name) noexcept {
        std::uint16_t cnt = 0;
        std::memcpy(&cnt, curr, sizeof(cnt));
        curr += sizeof(cnt);
        ancestor_count_ = 0U;
        for (std::uint16_t i = 0; i < cnt; ++i) {
            std::uint16_t nlen = 0;
            std::memcpy(&nlen, curr, sizeof(nlen));
            curr += sizeof(nlen);
            std::string_view sv(static_cast<const char*>(static_cast<const void*>(curr)), nlen);
            curr += nlen;
            std::uint64_t elapsed = 0;
            std::memcpy(&elapsed, curr, sizeof(elapsed));
            curr += sizeof(elapsed);
            if (auto static_sv = resolve_name(sv); static_sv.has_value() && ancestor_count_ < kMaxTrackedAncestors) {
                ancestor_entries_[ancestor_count_++] = ancestor_residence{*static_sv, elapsed};
            }
        }
    }

  private:
    struct ancestor_residence {
        std::string_view name{};
        std::uint64_t elapsed_ms{0};
    };

    static constexpr std::size_t kMaxTrackedAncestors = 8;

    void report_violation(std::string_view sname, std::uint64_t elapsed, std::uint64_t max_stay) {
        invariant_violation_info info{sname, elapsed, max_stay};
        last_violation_ = info;
        if (violation_fn_ != nullptr) {
            violation_fn_(info);
        } else if (violation_ctx_fn_ != nullptr) {
            violation_ctx_fn_(violation_ctx_, info);
#if !defined(FSMC_FREESTANDING)
        } else if (violation_handler_) {
            violation_handler_(info);
#endif
        }
    }

    std::uint64_t get_or_add_ancestor(std::string_view name, std::uint64_t delta_ms) noexcept {
        for (std::size_t i = 0; i < ancestor_count_; ++i) {
            if (ancestor_entries_[i].name == name) {
                ancestor_entries_[i].elapsed_ms += delta_ms;
                return ancestor_entries_[i].elapsed_ms;
            }
        }
        if (ancestor_count_ < kMaxTrackedAncestors) {
            ancestor_entries_[ancestor_count_] = ancestor_residence{name, delta_ms};
            return ancestor_entries_[ancestor_count_++].elapsed_ms;
        }
        return delta_ms;
    }

    std::uint64_t lookup_ancestor(std::string_view name) const noexcept {
        for (std::size_t i = 0; i < ancestor_count_; ++i) {
            if (ancestor_entries_[i].name == name) {
                return ancestor_entries_[i].elapsed_ms;
            }
        }
        return 0;
    }

    void erase_ancestor(std::string_view name) noexcept {
        for (std::size_t i = 0; i < ancestor_count_; ++i) {
            if (ancestor_entries_[i].name == name) {
                ancestor_entries_[i] = ancestor_entries_[ancestor_count_ - 1];
                --ancestor_count_;
                return;
            }
        }
    }

    template <typename Anc>
    void advance_ancestor_chain(std::uint64_t delta_ms) noexcept {
        if constexpr (has_time_invariant_v<Anc>) {
            (void)get_or_add_ancestor(get_state_name_static<Anc>(), delta_ms);
        }
        if constexpr (has_parent_type<Anc>::value) {
            advance_ancestor_chain<typename Anc::parent_type>(delta_ms);
        }
    }

    template <typename Anc, typename TransSrc, typename TransDst, bool IsLocal>
    void clear_exited_ancestors() noexcept {
        constexpr bool kept = IsLocal ? (is_substate_of_v<TransSrc, Anc> && is_substate_of_v<TransDst, Anc>)
                                      : (!std::is_same_v<TransSrc, Anc> && !std::is_same_v<TransDst, Anc> &&
                                         is_substate_of_v<TransSrc, Anc> && is_substate_of_v<TransDst, Anc>);
        if constexpr (!kept && has_time_invariant_v<Anc>) {
            erase_ancestor(get_state_name_static<Anc>());
        }
        if constexpr (has_parent_type<Anc>::value) {
            clear_exited_ancestors<typename Anc::parent_type, TransSrc, TransDst, IsLocal>();
        }
    }

    template <typename Anc, typename TransSrc, typename TransDst, bool IsLocal>
    void init_entered_ancestors() noexcept {
        constexpr bool kept = IsLocal ? (is_substate_of_v<TransSrc, Anc> && is_substate_of_v<TransDst, Anc>)
                                      : (!std::is_same_v<TransSrc, Anc> && !std::is_same_v<TransDst, Anc> &&
                                         is_substate_of_v<TransSrc, Anc> && is_substate_of_v<TransDst, Anc>);
        if constexpr (!kept && has_time_invariant_v<Anc>) {
            erase_ancestor(get_state_name_static<Anc>());
            (void)get_or_add_ancestor(get_state_name_static<Anc>(), 0);
        }
        if constexpr (has_parent_type<Anc>::value) {
            init_entered_ancestors<typename Anc::parent_type, TransSrc, TransDst, IsLocal>();
        }
    }

    template <typename Anc>
    bool check_ancestor_invariants() {
        if constexpr (has_time_invariant_v<Anc>) {
            const std::uint64_t elapsed = lookup_ancestor(get_state_name_static<Anc>());
            if (elapsed > state_max_stay_ms_v<Anc>) {
                report_violation(get_state_name_static<Anc>(), elapsed, state_max_stay_ms_v<Anc>);
                return false;
            }
        }
        if constexpr (has_parent_type<Anc>::value) {
            return check_ancestor_invariants<typename Anc::parent_type>();
        }
        return true;
    }

    template <typename Anc>
    bool restore_ancestor_violation() noexcept {
        if constexpr (has_time_invariant_v<Anc>) {
            const std::uint64_t elapsed = lookup_ancestor(get_state_name_static<Anc>());
            last_violation_ = invariant_violation_info{get_state_name_static<Anc>(), elapsed, state_max_stay_ms_v<Anc>};
            return true;
        }
        if constexpr (has_parent_type<Anc>::value) {
            return restore_ancestor_violation<typename Anc::parent_type>();
        }
        return false;
    }

    std::uint64_t residence_time_ms_{0};
    std::array<ancestor_residence, kMaxTrackedAncestors> ancestor_entries_{};
    std::size_t ancestor_count_{0};
    std::optional<invariant_violation_info> last_violation_{std::nullopt};
#if !defined(FSMC_FREESTANDING)
    std::function<void(const invariant_violation_info&)> violation_handler_{};
#endif
    violation_fn_ptr violation_fn_{nullptr};
    violation_ctx_fn_ptr violation_ctx_fn_{nullptr};
    void* violation_ctx_{nullptr};
};

// Zero-overhead empty invariant manager when NO states declare time invariants (0 bytes with [[no_unique_address]])
template <typename Table>
class invariant_manager<Table, false> {
  public:
    using violation_fn_ptr = void (*)(const invariant_violation_info&);
    using violation_ctx_fn_ptr = void (*)(void*, const invariant_violation_info&);

    constexpr void reset() noexcept {}
    constexpr void advance_time(std::uint64_t /*delta_ms*/) noexcept {}
    template <typename CurrentStateVariant>
    constexpr void advance_time(std::uint64_t /*delta_ms*/, const CurrentStateVariant& /*state_var*/) noexcept {}
    template <typename CurrentSrc, typename TransSrc, typename TransDst, bool IsLocal>
    constexpr void on_transition() noexcept {}
    constexpr void set_residence_time(std::uint64_t /*ms*/) noexcept {}
    [[nodiscard]] constexpr std::uint64_t state_residence_time() const noexcept { return 0; }
    [[nodiscard]] constexpr bool has_invariant_violation() const noexcept { return false; }
    [[nodiscard]] constexpr bool is_invariant_satisfied() const noexcept { return true; }
    [[nodiscard]] const std::optional<invariant_violation_info>& last_invariant_violation() const noexcept {
        static const std::optional<invariant_violation_info> empty_violation{std::nullopt};
        return empty_violation;
    }
    constexpr void clear_invariant_violation() noexcept {}
    template <typename CurrentStateVariant>
    constexpr void restore_violation(const CurrentStateVariant& /*state_var*/) noexcept {}
#if !defined(FSMC_FREESTANDING)
    void set_invariant_violation_handler(std::function<void(const invariant_violation_info&)> /*handler*/) noexcept {}
#endif
    void set_violation_handler(void (* /*handler*/)(const invariant_violation_info&)) noexcept {}
    void set_invariant_violation_handler(void (* /*handler*/)(const invariant_violation_info&)) noexcept {}
    void set_invariant_violation_handler(violation_ctx_fn_ptr /*fn*/, void* /*ctx*/) noexcept {}

    template <typename Callable, std::enable_if_t<std::is_convertible_v<Callable, violation_fn_ptr> &&
                                                      !std::is_same_v<std::decay_t<Callable>, violation_fn_ptr>,
                                                  int> = 0>
    void set_invariant_violation_handler(Callable&& /*handler*/) noexcept {}

    template <typename CurrentStateVariant>
    constexpr bool check_invariants(const CurrentStateVariant& /*state_var*/) const noexcept {
        return true;
    }

    [[nodiscard]] constexpr bool has_ancestor_entries() const noexcept { return false; }
    [[nodiscard]] constexpr std::size_t serialized_ancestors_size() const noexcept { return 0U; }
    constexpr std::size_t serialize_ancestors(std::uint8_t* /*dest*/) const noexcept { return 0U; }
    template <typename Resolver>
    constexpr bool validate_ancestors(const std::uint8_t*& /*curr*/, const std::uint8_t* /*end*/,
                                      Resolver&& /*resolve_name*/) const noexcept {
        return true;
    }
    template <typename Resolver>
    constexpr void deserialize_ancestors(const std::uint8_t*& /*curr*/, Resolver&& /*resolve_name*/) noexcept {}
};

}  // namespace detail
}  // namespace fsm
