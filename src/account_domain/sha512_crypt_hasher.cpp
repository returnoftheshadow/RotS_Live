#include "rots/account_domain/sha512_crypt_hasher.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rots::account_domain {
namespace {

constexpr std::string_view SHA512_CRYPT_PREFIX = "$6$";
constexpr std::string_view ROUNDS_PREFIX = "rounds=";
constexpr std::string_view CRYPT_B64_ALPHABET =
    "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
constexpr std::size_t MAX_SALT_LENGTH = 16;
constexpr std::size_t ENCODED_DIGEST_LENGTH = 86;
constexpr std::size_t SHA512_BLOCK_BYTES = 128;
constexpr std::size_t SHA512_DIGEST_BYTES = 64;
constexpr std::uint64_t ROUNDS_DEFAULT = Sha512CryptHasher::DEFAULT_ROUNDS;
constexpr std::uint64_t ROUNDS_MIN = 1'000;
constexpr std::uint64_t ROUNDS_MAX = 999'999'999;
// Operational round ceiling enforced by hash() and matches(), below spec ROUNDS_MAX.
constexpr std::uint64_t MAX_VERIFY_ROUNDS = 1'000'000;
// Matches libxcrypt's CRYPT_MAX_PASSPHRASE_SIZE (512) minus the terminating NUL.
constexpr std::size_t MAX_SECRET_BYTES = 511;

// FIPS 180-4 SHA-512 round constants.
constexpr std::array<std::uint64_t, 80> SHA512_K = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};

using Sha512Digest = std::array<std::uint8_t, SHA512_DIGEST_BYTES>;

// Overwrites sensitive byte storage using a volatile pointer to discourage dead-store removal.
void wipe_bytes(std::uint8_t* data, std::size_t length) noexcept
{
    volatile std::uint8_t* target = data;
    for (std::size_t index = 0; index < length; ++index) {
        target[index] = 0;
    }
}

void wipe_vector(std::vector<std::uint8_t>& buffer) noexcept
{
    if (!buffer.empty()) {
        wipe_bytes(buffer.data(), buffer.size());
    }
}

void wipe_string(std::string& text) noexcept
{
    volatile char* target = text.data();
    for (std::size_t index = 0; index < text.size(); ++index) {
        target[index] = '\0';
    }
}

// Ensures sensitive local buffers are wiped even if an allocation throws.
template <typename WipeFn>
class ScopeWipe final {
public:
    explicit ScopeWipe(WipeFn wipe) noexcept
        : wipe_(std::move(wipe))
    {
    }

    ScopeWipe(const ScopeWipe&) = delete;
    ScopeWipe& operator=(const ScopeWipe&) = delete;

    ~ScopeWipe() noexcept
    {
        wipe_();
    }

private:
    WipeFn wipe_; // Cleanup callback run on scope exit.
};

std::uint64_t rotr64(std::uint64_t value, unsigned shift) noexcept
{
    return (value >> shift) | (value << (64U - shift));
}

std::uint64_t read_be64(const std::uint8_t* bytes) noexcept
{
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < 8; ++index) {
        value = (value << 8U) | static_cast<std::uint64_t>(bytes[index]);
    }
    return value;
}

void write_be64(std::uint64_t value, std::uint8_t* out_bytes) noexcept
{
    for (std::size_t index = 0; index < 8; ++index) {
        out_bytes[index] = static_cast<std::uint8_t>(value >> (56U - index * 8U));
    }
}

// Streaming FIPS 180-4 SHA-512 implementation with internal scratch wiping on finalize.
class Sha512State {
public:
    // Initializes the state to the standard FIPS 180-4 SHA-512 IV.
    Sha512State() noexcept
    {
        reset();
    }

    // Wipes buffered input and running hash state on destruction.
    ~Sha512State() noexcept
    {
        wipe_bytes(block_.data(), block_.size());
        volatile std::uint64_t* target = state_.data();
        for (std::size_t index = 0; index < state_.size(); ++index) {
            target[index] = 0;
        }
    }

    // Resets the hash state and bit counters to begin a new message.
    void reset() noexcept
    {
        state_ = {
            0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
            0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
            0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
        };
        total_low_ = 0;
        total_high_ = 0;
        buffered_ = 0;
    }

    // Feeds length bytes from data into the running SHA-512 digest.
    void update(const std::uint8_t* data, std::size_t length) noexcept
    {
        if (length == 0) {
            return;
        }
        const std::uint64_t added_bits_low = static_cast<std::uint64_t>(length) << 3U;
        const std::uint64_t added_bits_high = static_cast<std::uint64_t>(length) >> 61U;
        total_low_ += added_bits_low;
        if (total_low_ < added_bits_low) {
            ++total_high_;
        }
        total_high_ += added_bits_high;

        std::size_t offset = 0;
        if (buffered_ > 0) {
            const std::size_t needed = SHA512_BLOCK_BYTES - buffered_;
            const std::size_t chunk = std::min(needed, length);
            std::copy_n(data, chunk, block_.data() + buffered_);
            buffered_ += chunk;
            offset += chunk;
            if (buffered_ == SHA512_BLOCK_BYTES) {
                compress(block_.data());
                buffered_ = 0;
            }
        }

        while (offset + SHA512_BLOCK_BYTES <= length) {
            compress(data + offset);
            offset += SHA512_BLOCK_BYTES;
        }

        if (offset < length) {
            const std::size_t remaining = length - offset;
            std::copy_n(data + offset, remaining, block_.data());
            buffered_ = remaining;
        }
    }

    // Feeds the raw bytes of text into the running SHA-512 digest.
    void update(std::string_view text) noexcept
    {
        update(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    }

    // Feeds a 64-byte SHA-512 digest into the running SHA-512 digest.
    void update(const Sha512Digest& digest) noexcept
    {
        update(digest.data(), digest.size());
    }

    // Pads the message, writes the 64-byte digest to out_digest, wipes the block buffer, and
    // resets internal state for reuse.
    void finalize(Sha512Digest& out_digest) noexcept
    {
        block_[buffered_++] = 0x80U;
        if (buffered_ > SHA512_BLOCK_BYTES - 16) {
            std::fill(block_.begin() + buffered_, block_.end(), 0);
            compress(block_.data());
            buffered_ = 0;
        }
        std::fill(block_.begin() + buffered_, block_.end() - 16, 0);
        write_be64(total_high_, block_.data() + SHA512_BLOCK_BYTES - 16);
        write_be64(total_low_, block_.data() + SHA512_BLOCK_BYTES - 8);
        compress(block_.data());

        for (std::size_t index = 0; index < state_.size(); ++index) {
            write_be64(state_[index], out_digest.data() + index * 8);
        }
        wipe_bytes(block_.data(), block_.size());
        reset();
    }

private:
    void compress(const std::uint8_t* block) noexcept
    {
        std::array<std::uint64_t, 80> words {};
        for (std::size_t index = 0; index < 16; ++index) {
            words[index] = read_be64(block + index * 8);
        }

        for (std::size_t index = 16; index < 80; ++index) {
            const std::uint64_t word15 = words[index - 15];
            const std::uint64_t rot1 = rotr64(word15, 1U);
            const std::uint64_t rot8 = rotr64(word15, 8U);
            const std::uint64_t sigma0 = rot1 ^ rot8 ^ (word15 >> 7U);

            const std::uint64_t word2 = words[index - 2];
            const std::uint64_t rot19 = rotr64(word2, 19U);
            const std::uint64_t rot61 = rotr64(word2, 61U);
            const std::uint64_t sigma1 = rot19 ^ rot61 ^ (word2 >> 6U);
            words[index] = words[index - 16] + sigma0 + words[index - 7] + sigma1;
        }

        std::uint64_t work_a = state_[0];
        std::uint64_t work_b = state_[1];
        std::uint64_t work_c = state_[2];
        std::uint64_t work_d = state_[3];
        std::uint64_t work_e = state_[4];
        std::uint64_t work_f = state_[5];
        std::uint64_t work_g = state_[6];
        std::uint64_t work_h = state_[7];

        for (std::size_t index = 0; index < 80; ++index) {
            const std::uint64_t rot_e14 = rotr64(work_e, 14U);
            const std::uint64_t rot_e18 = rotr64(work_e, 18U);
            const std::uint64_t rot_e41 = rotr64(work_e, 41U);
            const std::uint64_t sum1 = rot_e14 ^ rot_e18 ^ rot_e41;
            const std::uint64_t choose = (work_e & work_f) ^ ((~work_e) & work_g);
            const std::uint64_t temp1 = work_h + sum1 + choose + SHA512_K[index] + words[index];

            const std::uint64_t rot_a28 = rotr64(work_a, 28U);
            const std::uint64_t rot_a34 = rotr64(work_a, 34U);
            const std::uint64_t rot_a39 = rotr64(work_a, 39U);
            const std::uint64_t sum0 = rot_a28 ^ rot_a34 ^ rot_a39;
            const std::uint64_t maj = (work_a & work_b) ^ (work_a & work_c) ^ (work_b & work_c);
            const std::uint64_t temp2 = sum0 + maj;

            work_h = work_g;
            work_g = work_f;
            work_f = work_e;
            work_e = work_d + temp1;
            work_d = work_c;
            work_c = work_b;
            work_b = work_a;
            work_a = temp1 + temp2;
        }

        state_[0] += work_a;
        state_[1] += work_b;
        state_[2] += work_c;
        state_[3] += work_d;
        state_[4] += work_e;
        state_[5] += work_f;
        state_[6] += work_g;
        state_[7] += work_h;

        volatile std::uint64_t* target = words.data();
        for (std::size_t index = 0; index < words.size(); ++index) {
            target[index] = 0;
        }
    }

    std::array<std::uint64_t, 8> state_ {}; // Running SHA-512 hash state words.
    std::array<std::uint8_t, SHA512_BLOCK_BYTES> block_ {}; // Partial 128-byte input block.
    std::uint64_t total_low_ = 0; // Low 64 bits of total message bit length.
    std::uint64_t total_high_ = 0; // High 64 bits of total message bit length.
    std::size_t buffered_ = 0; // Number of valid bytes stored in block_.
};

// Parsed representation of a SHA-512-crypt salt specification.
struct ParsedSaltSpec {
    std::string salt; // Effective salt (truncated to at most 16 bytes per spec).
    std::uint64_t rounds = ROUNDS_DEFAULT; // Clamped iteration count.
    bool rounds_custom = false; // True when output must emit "rounds=<N>$".
};

bool is_crypt_b64_char(char character) noexcept
{
    return CRYPT_B64_ALPHABET.find(character) != std::string_view::npos;
}

bool is_valid_salt_chars(std::string_view salt) noexcept
{
    for (const char character : salt) {
        if (!is_crypt_b64_char(character)) {
            return false;
        }
    }
    return true;
}

// Parses decimal rounds value, rejecting empty/non-digit input and saturating above ROUNDS_MAX.
bool parse_rounds_value(std::string_view digits, std::uint64_t& out_rounds) noexcept
{
    if (digits.empty()) {
        return false;
    }
    std::uint64_t value = 0;
    for (const char character : digits) {
        if (character < '0' || character > '9') {
            return false;
        }
        const auto digit = static_cast<std::uint64_t>(character - '0');
        if (value > ROUNDS_MAX || (ROUNDS_MAX - digit) / 10 < value) {
            value = ROUNDS_MAX;
        } else {
            value = value * 10 + digit;
        }
    }
    out_rounds = std::clamp(value, ROUNDS_MIN, ROUNDS_MAX);
    return true;
}

// Parses either a full "$6$[rounds=<N>$]<salt>[$...]" spec or a raw crypt-base64 salt.
std::optional<ParsedSaltSpec> parse_salt_spec(std::string_view salt_spec)
{
    ParsedSaltSpec parsed;
    std::string_view remaining = salt_spec;
    if (remaining.rfind(SHA512_CRYPT_PREFIX, 0) == 0) {
        remaining.remove_prefix(SHA512_CRYPT_PREFIX.size());
        if (remaining.rfind(ROUNDS_PREFIX, 0) == 0) {
            remaining.remove_prefix(ROUNDS_PREFIX.size());
            const std::size_t delimiter = remaining.find('$');
            if (delimiter == std::string_view::npos) {
                return std::nullopt;
            }

            const std::string_view rounds_digits = remaining.substr(0, delimiter);
            if (!parse_rounds_value(rounds_digits, parsed.rounds)) {
                return std::nullopt;
            }
            parsed.rounds_custom = true;
            remaining.remove_prefix(delimiter + 1);
        }
        const std::size_t salt_end = remaining.find('$');
        if (salt_end != std::string_view::npos) {
            remaining = remaining.substr(0, salt_end);
        }
    } else if (remaining.find('$') != std::string_view::npos) {
        return std::nullopt;
    }

    const bool has_nul = remaining.find('\0') != std::string_view::npos;
    const bool has_newline = remaining.find('\n') != std::string_view::npos;
    if (remaining.empty() || has_nul || has_newline) {
        return std::nullopt;
    }

    if (!is_valid_salt_chars(remaining)) {
        return std::nullopt;
    }
    const std::size_t salt_length = std::min(remaining.size(), MAX_SALT_LENGTH);
    const std::string_view salt_slice = remaining.substr(0, salt_length);
    parsed.salt.assign(salt_slice);
    return parsed;
}

// Validates that stored_hash is a canonical "$6$[rounds=<1000..1000000>$]<1..16 b64>$<86 b64>"
// verifier before running any key-stretching iterations.
bool is_valid_stored_hash(std::string_view stored_hash) noexcept
{
    if (stored_hash.rfind(SHA512_CRYPT_PREFIX, 0) != 0) {
        return false;
    }
    std::string_view remaining = stored_hash.substr(SHA512_CRYPT_PREFIX.size());

    if (remaining.rfind(ROUNDS_PREFIX, 0) == 0) {
        remaining.remove_prefix(ROUNDS_PREFIX.size());
        const std::size_t rounds_end = remaining.find('$');
        if (rounds_end == std::string_view::npos || rounds_end == 0) {
            return false;
        }
        const std::string_view digits = remaining.substr(0, rounds_end);
        if (digits.front() == '0') {
            return false;
        }
        std::uint64_t parsed_rounds = 0;
        for (const char character : digits) {
            if (character < '0' || character > '9') {
                return false;
            }
            const auto digit = static_cast<std::uint64_t>(character - '0');
            if (parsed_rounds > (ROUNDS_MAX - digit) / 10) {
                return false;
            }
            parsed_rounds = parsed_rounds * 10 + digit;
        }

        if (parsed_rounds < ROUNDS_MIN || parsed_rounds > MAX_VERIFY_ROUNDS) {
            return false;
        }
        remaining.remove_prefix(rounds_end + 1);
    }

    const std::size_t salt_end = remaining.find('$');
    if (salt_end == std::string_view::npos || salt_end == 0 || salt_end > MAX_SALT_LENGTH) {
        return false;
    }
    const std::string_view salt_part = remaining.substr(0, salt_end);
    if (!is_valid_salt_chars(salt_part)) {
        return false;
    }
    const std::string_view digest_part = remaining.substr(salt_end + 1);
    if (digest_part.size() != ENCODED_DIGEST_LENGTH) {
        return false;
    }
    return is_valid_salt_chars(digest_part);
}

// Appends count 6-bit groups (LSB first) to out_encoded using the crypt base64 alphabet.
void append_b64_from_24bit(std::uint8_t byte2, std::uint8_t byte1, std::uint8_t byte0, int count,
    std::string& out_encoded)
{
    std::uint32_t value = (static_cast<std::uint32_t>(byte2) << 16U)
        | (static_cast<std::uint32_t>(byte1) << 8U) | static_cast<std::uint32_t>(byte0);
    for (int index = 0; index < count; ++index) {
        out_encoded.push_back(CRYPT_B64_ALPHABET[value & 0x3fU]);
        value >>= 6U;
    }
}

// Encodes a 64-byte SHA-512 digest into 86 crypt-base64 characters in spec byte order.
std::string encode_digest(const Sha512Digest& digest)
{
    std::string encoded;
    encoded.reserve(ENCODED_DIGEST_LENGTH);
    append_b64_from_24bit(digest[0], digest[21], digest[42], 4, encoded);
    append_b64_from_24bit(digest[22], digest[43], digest[1], 4, encoded);
    append_b64_from_24bit(digest[44], digest[2], digest[23], 4, encoded);
    append_b64_from_24bit(digest[3], digest[24], digest[45], 4, encoded);
    append_b64_from_24bit(digest[25], digest[46], digest[4], 4, encoded);
    append_b64_from_24bit(digest[47], digest[5], digest[26], 4, encoded);
    append_b64_from_24bit(digest[6], digest[27], digest[48], 4, encoded);
    append_b64_from_24bit(digest[28], digest[49], digest[7], 4, encoded);
    append_b64_from_24bit(digest[50], digest[8], digest[29], 4, encoded);
    append_b64_from_24bit(digest[9], digest[30], digest[51], 4, encoded);
    append_b64_from_24bit(digest[31], digest[52], digest[10], 4, encoded);
    append_b64_from_24bit(digest[53], digest[11], digest[32], 4, encoded);
    append_b64_from_24bit(digest[12], digest[33], digest[54], 4, encoded);
    append_b64_from_24bit(digest[34], digest[55], digest[13], 4, encoded);
    append_b64_from_24bit(digest[56], digest[14], digest[35], 4, encoded);
    append_b64_from_24bit(digest[15], digest[36], digest[57], 4, encoded);
    append_b64_from_24bit(digest[37], digest[58], digest[16], 4, encoded);
    append_b64_from_24bit(digest[59], digest[17], digest[38], 4, encoded);
    append_b64_from_24bit(digest[18], digest[39], digest[60], 4, encoded);
    append_b64_from_24bit(digest[40], digest[61], digest[19], 4, encoded);
    append_b64_from_24bit(digest[62], digest[20], digest[41], 4, encoded);
    append_b64_from_24bit(0, 0, digest[63], 2, encoded);
    return encoded;
}

// Implements Ulrich Drepper's SHA-512-crypt algorithm (steps 1-22).
std::string run_sha512_crypt(std::string_view secret, const ParsedSaltSpec& spec)
{
    Sha512State state;
    Sha512Digest digest_a {};
    Sha512Digest digest_b {};
    std::vector<std::uint8_t> p_bytes;
    std::vector<std::uint8_t> s_bytes;
    const ScopeWipe wipe_all([&]() -> void {
        wipe_bytes(digest_a.data(), digest_a.size());
        wipe_bytes(digest_b.data(), digest_b.size());
        wipe_vector(p_bytes);
        wipe_vector(s_bytes);
    });

    // Steps 4-8: alternate digest B from secret + salt + secret.
    state.update(secret);
    state.update(spec.salt);
    state.update(secret);
    state.finalize(digest_b);

    // Steps 1-3, 9-12: digest A from secret + salt + repeated B + length-bit mix.
    state.update(secret);
    state.update(spec.salt);
    std::size_t remaining_key = secret.size();
    while (remaining_key > SHA512_DIGEST_BYTES) {
        state.update(digest_b);
        remaining_key -= SHA512_DIGEST_BYTES;
    }
    state.update(digest_b.data(), remaining_key);

    for (std::size_t bits = secret.size(); bits > 0; bits >>= 1U) {
        if ((bits & 1U) != 0) {
            state.update(digest_b);
        } else {
            state.update(secret);
        }
    }
    state.finalize(digest_a);

    // Steps 13-16: password-derived sequence P matching secret length.
    for (std::size_t index = 0; index < secret.size(); ++index) {
        state.update(secret);
    }
    state.finalize(digest_b);

    p_bytes.reserve(secret.size());
    remaining_key = secret.size();
    while (remaining_key > SHA512_DIGEST_BYTES) {
        p_bytes.insert(p_bytes.end(), digest_b.begin(), digest_b.end());
        remaining_key -= SHA512_DIGEST_BYTES;
    }
    const auto p_tail_end = digest_b.begin() + remaining_key;
    p_bytes.insert(p_bytes.end(), digest_b.begin(), p_tail_end);

    // Steps 17-20: salt-derived sequence S matching salt length.
    const std::size_t salt_rounds = 16U + static_cast<std::size_t>(digest_a[0]);
    for (std::size_t index = 0; index < salt_rounds; ++index) {
        state.update(spec.salt);
    }
    state.finalize(digest_b);

    const auto s_end = digest_b.begin() + spec.salt.size();
    s_bytes.assign(digest_b.begin(), s_end);

    // Step 21: key-stretching loop.
    for (std::uint64_t round = 0; round < spec.rounds; ++round) {
        if ((round & 1ULL) != 0) {
            state.update(p_bytes.data(), p_bytes.size());
        } else {
            state.update(digest_a);
        }

        if (round % 3ULL != 0) {
            state.update(s_bytes.data(), s_bytes.size());
        }

        if (round % 7ULL != 0) {
            state.update(p_bytes.data(), p_bytes.size());
        }

        if ((round & 1ULL) != 0) {
            state.update(digest_a);
        } else {
            state.update(p_bytes.data(), p_bytes.size());
        }
        state.finalize(digest_a);
    }

    std::string output(SHA512_CRYPT_PREFIX);
    if (spec.rounds_custom) {
        output.append(ROUNDS_PREFIX);
        const std::string rounds_text = std::to_string(spec.rounds);
        output.append(rounds_text);
        output.push_back('$');
    }
    output.append(spec.salt);
    output.push_back('$');
    const std::string encoded_digest = encode_digest(digest_a);
    output.append(encoded_digest);
    return output;
}

// Compares two equal-length candidate strings without early exit on first mismatch.
bool constant_time_equal(std::string_view left, std::string_view right) noexcept
{
    if (left.size() != right.size()) {
        return false;
    }
    volatile unsigned char difference = 0;
    for (std::size_t index = 0; index < left.size(); ++index) {
        difference = static_cast<unsigned char>(
            difference | static_cast<unsigned char>(left[index] ^ right[index]));
    }
    return difference == 0;
}

} // namespace

std::optional<std::string> Sha512CryptHasher::compute_verifier(std::string_view secret,
    std::string_view salt_spec)
{
    if (secret.size() > MAX_SECRET_BYTES || secret.find('\0') != std::string_view::npos) {
        return std::nullopt;
    }
    const std::optional<ParsedSaltSpec> parsed = parse_salt_spec(salt_spec);
    if (!parsed) {
        return std::nullopt;
    }
    return run_sha512_crypt(secret, *parsed);
}

std::optional<HashedSecret> Sha512CryptHasher::hash(std::string_view secret)
{
    if (secret.size() > MAX_SECRET_BYTES || secret.find('\0') != std::string_view::npos
        || hash_rounds < ROUNDS_MIN || hash_rounds > MAX_VERIFY_ROUNDS) {
        return std::nullopt;
    }
    std::string salt;
    salt.reserve(MAX_SALT_LENGTH);
    try {
        std::random_device random_source;
        std::uniform_int_distribution<std::size_t> distribution(0, CRYPT_B64_ALPHABET.size() - 1);
        for (std::size_t index = 0; index < MAX_SALT_LENGTH; ++index) {
            const std::size_t alphabet_index = distribution(random_source);
            salt.push_back(CRYPT_B64_ALPHABET[alphabet_index]);
        }
    } catch (...) {
        return std::nullopt;
    }
    std::string salt_spec(SHA512_CRYPT_PREFIX);
    if (hash_rounds != DEFAULT_ROUNDS) {
        salt_spec.append(ROUNDS_PREFIX);
        const std::string rounds_text = std::to_string(hash_rounds);
        salt_spec.append(rounds_text);
        salt_spec.push_back('$');
    }
    salt_spec.append(salt);
    salt_spec.push_back('$');
    std::optional<std::string> verifier = compute_verifier(secret, salt_spec);
    if (!verifier) {
        return std::nullopt;
    }
    return HashedSecret { std::move(*verifier), std::move(salt) };
}

bool Sha512CryptHasher::matches(std::string_view secret, std::string_view stored_hash)
{
    const bool secret_has_nul = secret.find('\0') != std::string_view::npos;
    const bool hash_has_nul = stored_hash.find('\0') != std::string_view::npos;
    if (stored_hash.empty() || secret.size() > MAX_SECRET_BYTES || secret_has_nul || hash_has_nul) {
        return false;
    }

    if (!is_valid_stored_hash(stored_hash)) {
        return false;
    }
    const std::size_t digest_delimiter = stored_hash.rfind('$');
    const std::string_view salt_spec = stored_hash.substr(0, digest_delimiter + 1);
    std::optional<std::string> computed = compute_verifier(secret, salt_spec);
    if (!computed) {
        return false;
    }
    const bool matched = constant_time_equal(*computed, stored_hash);
    wipe_string(*computed);
    return matched;
}

} // namespace rots::account_domain
