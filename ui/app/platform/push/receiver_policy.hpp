/*!
 * @file        ui/app/platform/push/receiver_policy.hpp
 * @brief       Shared notification receiver policy.
 *
 * @details
 * Validates opaque wake receipts, subscription binding and activation eligibility.
 *
 * @author      Genyleap contributors
 * @since       01 Dec 2026
 * @copyright   Copyright (c) 2026 Genyleap.
 * @license     See LICENSE in repository root (GPL-3.0-only).
 */

#pragma once

// A small standard-C++ policy shared by the Android headless receiver and
// host tests. No Qt, Firebase, account credentials, JNI or platform storage.
// The Android adapter serializes calls and owns durable device state.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace genycaster::push {
[[nodiscard]] constexpr bool alphaNumeric(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}
[[nodiscard]] constexpr bool subscriptionId(std::string_view id) noexcept
{
    if (id.size() != 36) return false;
    for (std::size_t i = 0; i < id.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (id[i] != '-') return false;
        } else if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return false;
    }
    return true;
}
[[nodiscard]] constexpr bool eventId(std::string_view event) noexcept
{
    return !event.empty() && event.size() <= 192 && !event.starts_with("prove:")
        && std::ranges::all_of(event, [](char c) { return alphaNumeric(c) || c == ':' || c == '_' || c == '-'; });
}
[[nodiscard]] constexpr bool endpointToken(std::string_view token) noexcept
{
    return token.size() >= 20 && token.size() <= 4096
        && std::ranges::all_of(token, [](char c) { return alphaNumeric(c) || c == ':' || c == '_' || c == '-'; });
}
[[nodiscard]] constexpr bool proofSecret(std::string_view secret) noexcept
{
    return secret.size() == 43
        && std::ranges::all_of(secret, [](char c) { return alphaNumeric(c) || c == '_' || c == '-'; });
}
[[nodiscard]] constexpr bool activationAllowed(std::string_view id, std::string_view event,
                                              std::string_view binding) noexcept
{
    return subscriptionId(id) && id == binding && (event.empty() || eventId(event));
}

enum class Disposition : int { ignore, proof, notify };
enum class TokenStatus { success, denied, failed };
enum class TokenFormat { opaque, wnsUri };
[[nodiscard]] constexpr bool jsonSafeWnsUri(std::string_view token) noexcept
{
    return token.starts_with("https://") && token.size() <= 4096 &&
        std::ranges::all_of(token, [](char c) {
            return c >= '!' && c <= '~' && c != '"' && c != '\\';
        });
}

class ReceiverPolicy final {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using Generation = std::int64_t;

    [[nodiscard]] Generation begin() noexcept
    {
        cancel();
        m_active = true;
        return m_generation;
    }
    void cancel() noexcept
    {
        // No stale async completion can resurrect an earlier attempt.
        m_generation = m_generation == std::numeric_limits<Generation>::max() ? 1 : m_generation + 1;
        m_active = false;
        m_tokenReady = false;
        m_completed = false;
        m_rotation = -1;
        m_until = {};
        m_result.clear();
        m_proofs.clear();
    }
    [[nodiscard]] bool isCurrent(Generation generation) const noexcept
    {
        return m_active && generation == m_generation;
    }
    void complete(Generation generation, TokenStatus status, std::string_view token,
                  std::int64_t rotation, Time now, TokenFormat format = TokenFormat::opaque)
    {
        if (!isCurrent(generation) || m_completed) return;
        m_completed = true;
        if (status == TokenStatus::denied) m_result = R"({"permission":"denied"})";
        else if (status != TokenStatus::success || !(format == TokenFormat::wnsUri ? jsonSafeWnsUri(token) : endpointToken(token)) || rotation < 0)
            m_result = R"({"error":"registration_failed"})";
        else {
            // Both accepted formats admit JSON-safe ASCII only; the WNS adapter also checks the host.
            m_result = R"({"endpoint":")" + std::string(token) + R"(","permission":"granted"})";
            m_tokenReady = true;
            m_rotation = rotation;
            m_until = now + std::chrono::seconds(90);
        }
    }
    [[nodiscard]] std::string takeToken() { return std::exchange(m_result, {}); }
    [[nodiscard]] std::int64_t bindingRotation(std::string_view id, Time now) const noexcept
    {
        // A response for a cancelled, expired or unsuccessful registration
        // must never bind a destination locally.
        return subscriptionId(id) && m_active && m_tokenReady && now <= m_until ? m_rotation : -1;
    }
    [[nodiscard]] Disposition receive(std::string_view version, std::string_view kind,
                                      std::string_view id, std::string_view event,
                                      std::string_view binding, std::string_view previous,
                                      bool permitted, Time now)
    {
        if (!permitted || kind != "inbox-wake" || !subscriptionId(id)) return Disposition::ignore;
        if (version == "2" && event.starts_with("prove:")) {
            const auto secret = event.substr(6);
            if (!m_active || !m_tokenReady || now > m_until || !proofSecret(secret)) return Disposition::ignore;
            const auto existing = std::ranges::find_if(m_proofs, [id](const auto& p) { return p.first == id; });
            if (existing != m_proofs.end()) return Disposition::ignore;
            if (m_proofs.size() >= 8) m_proofs.erase(m_proofs.begin());
            m_proofs.emplace_back(id, secret);
            return Disposition::proof;
        }
        if (id != binding) return Disposition::ignore;
        if (version == "1") return event.empty() ? Disposition::notify : Disposition::ignore;
        return version == "2" && eventId(event) && event != previous
            ? Disposition::notify : Disposition::ignore;
    }
    [[nodiscard]] std::string takeProof(std::string_view id, Time now)
    {
        if (!m_active || !m_tokenReady || now > m_until) {
            m_proofs.clear();
            return {};
        }
        const auto found = std::ranges::find_if(m_proofs, [id](const auto& p) { return p.first == id; });
        if (found == m_proofs.end()) return {};
        auto secret = std::move(found->second);
        m_proofs.erase(found);
        return secret;
    }

private:
    Generation m_generation{};
    bool m_active{};
    bool m_tokenReady{};
    bool m_completed{};
    std::int64_t m_rotation{-1};
    Time m_until{};
    std::string m_result{};
    std::vector<std::pair<std::string, std::string>> m_proofs{};
};
} // namespace genycaster::push
