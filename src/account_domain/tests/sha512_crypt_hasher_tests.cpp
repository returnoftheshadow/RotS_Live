#include "rots/account_domain/sha512_crypt_hasher.h"

#include <gtest/gtest.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rots::account_domain {
namespace {

    // Valid crypt-base64 alphabet characters.
    constexpr std::string_view CRYPT_B64 = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

    bool all_crypt_b64(std::string_view text)
    {
        for (const char character : text) {
            if (CRYPT_B64.find(character) == std::string_view::npos) {
                return false;
            }
        }
        return true;
    }

// Official test vectors from Ulrich Drepper's SHA-crypt specification (SHA-512-crypt).
TEST(Sha512CryptHasher, MatchesDrepperSpecificationVectors)
{
    // One expected password/salt/verifier triplet from the SHA-crypt specification.
    struct Vector {
        std::string_view key; // Plaintext password input.
        std::string_view salt; // Salt specification including prefix and optional rounds.
        std::string_view expected; // Expected encoded verifier string.
    };
    const Vector vectors[] = {
        { "Hello world!", "$6$saltstring",
            "$6$saltstring$svn8UoSVapNtMuq1ukKS4tPQd8iKwSMHWjl/O817G3uBnIFNjnQJuesI68u4OTLiBFdcbYEdFCoEOfaS35inz1" },
        { "Hello world!", "$6$rounds=10000$saltstringsaltstring",
            "$6$rounds=10000$saltstringsaltst$OW1/O6BYHV6BcXZu8QVeXbDWra3Oeqh0sbHbbMCVNSnCM/UrjmM0Dp8vOuZeHBy/YTBmSK6H9qs/y3RnOaw5v." },
        { "This is just a test", "$6$rounds=5000$toolongsaltstring",
            "$6$rounds=5000$toolongsaltstrin$lQ8jolhgVRVhY4b5pZKaysCLi0QBxGoNeKQzQ3glMhwllF7oGDZxUhx1yxdYcz/e1JSbq3y6JMxxl8audkUEm0" },
        { "a very much longer text to encrypt.  This one even stretches over morethan one line.",
            "$6$rounds=1400$anotherlongsaltstring",
            "$6$rounds=1400$anotherlongsalts$POfYwTEok97VWcjxIiSOjiykti.o/pQs.wPvMxQ6Fm7I6IoYN3CmLs66x9t0oSwbtEW7o7UmJEiDwGqd8p4ur1" },
        { "we have a short salt string but not a short password", "$6$rounds=77777$short",
            "$6$rounds=77777$short$WuQyW2YR.hBNpjjRhpYD/ifIw05xdfeEyQoMxIXbkvr0gge1a1x3yRULJ5CCaUeOxFmtlcGZelFl5CxtgfiAc0" },
        { "a short string", "$6$rounds=123456$asaltof16chars..",
            "$6$rounds=123456$asaltof16chars..$BtCwjqMJGx5hrJhZywWvt0RLE8uZ4oPwcelCjmw2kSYu.Ec6ycULevoBK25fs2xXgMNrCzIMVcgEJAstJeonj1" },
        { "the minimum number is still observed", "$6$rounds=10$roundstoolow",
            "$6$rounds=1000$roundstoolow$kUMsbe306n21p9R.FRkW3IGn.S9NPN0x50YhH1xhLsPuWGsUSklZt58jaTfF4ZEQpyUNGc0dqbpBYYBaHHrsX." },
    };

    Sha512CryptHasher hasher;
    for (const Vector& entry : vectors) {
        const std::optional<std::string> computed = Sha512CryptHasher::compute_verifier(entry.key, entry.salt);
        ASSERT_TRUE(computed.has_value()) << "Failed for salt " << entry.salt;
        EXPECT_EQ(*computed, entry.expected) << "Mismatch for salt " << entry.salt;
        EXPECT_TRUE(hasher.matches(entry.key, entry.expected)) << "matches() failed for " << entry.salt;
        EXPECT_FALSE(hasher.matches(std::string(entry.key) + "x", entry.expected));
    }
}

// Vectors pinned from Ubuntu 22.04 libxcrypt crypt(3) covering SHA-512 block/digest boundaries.
TEST(Sha512CryptHasher, MatchesLinuxLibxcryptBoundaryVectors)
{
    // One libxcrypt reference case keyed by password length.
    struct BoundaryVector {
        std::size_t key_length; // Number of 'a' bytes in the password (0 for empty).
        std::string_view salt; // Salt specification passed to crypt(3).
        std::string_view expected; // Exact output returned by Ubuntu 22.04 crypt(3).
    };
    const BoundaryVector vectors[] = {
        { 0, "$6$rawsalt1",
            "$6$rawsalt1$zUfhQjkom2xWDizh9cHrXih1M2JwvEJETy8niqYCeQk.1nACFfh1XV5GiayZFkjTUJG/wq2bSL5SDBWJ02vWl0" },
        { 48, "$6$1234567890123456",
            "$6$1234567890123456$RqZ0kN.0KzbbukdtaKw3Go1b02uQyUT2HvLame1om9Z.FvU2N2GMTFQeTERKwWjWLv35uAI.FL5berJSLxoC9/" },
        { 56, "$6$1234567890123456",
            "$6$1234567890123456$LCfj2/2TDv.8SkIZuyr5BVoGnfFK3TK.CivPiAc/6c3mfztvnwcIKpxWV2aXy0ptfEXcLv17X4.eeKCTzMlQN/" },
        { 63, "$6$s",
            "$6$s$2lVndakd4i0m/8qnbI3D/2ApRulzCLmVjNzmLqrbYs9.bNISaBLLc2eLlNOgqdSIJ.lvcLOWI/s93IvII9PFz0" },
        { 64, "$6$123456789012345",
            "$6$123456789012345$l24MhpvcsmiD57dScQrmi2o.JkbPKedlMyLD76ll98okOzBm6RYtkaTxy/aIDN2aFGWq9ZW9v4D.ViJk72C3.1" },
        { 65, "$6$12345678901234567",
            "$6$1234567890123456$wQc2qNTkeKaCD8c5sSOTmllGY3vQP7dP8WhBc9v0R/TsbGr6kmp2jR9tyIhwJjKRc2ngpHWF0duB3z8sjYNEh/" },
        { 111, "$6$saltstring",
            "$6$saltstring$J4zkLBVsURHRSmaOR8u6Yd6maEXFB3zkq6rQirc3tdYaCsKmDmMm1S4PGiyFFAgKKqq..HTrOcaGtRjsCWgQg0" },
        { 112, "$6$saltstring",
            "$6$saltstring$Jv22Y3fsgRvM.Povif2.Wkgpkn9.ZYVzq6JGXO1TPa8qqr0hJE4DbnRk3.BXbXg.quyAboGo5uYLzHx928H1J0" },
        { 127, "$6$saltstring",
            "$6$saltstring$GHFwJQgAmgnJPZJWthWpJMehbikyXfwvFVbjaQq.zkKllG6tPzge2pDMLYwvVtg4XYAWCNUR47kpjQ0UIH1///" },
        { 128, "$6$saltstring",
            "$6$saltstring$ajS7nQp0NdN4wAr0LRLSmSMZZxB4kTyKRPG3ITitIoqHai0ACgIGal1qjka7t3RbyKLP8y40.T4sq9dOj9/FR1" },
        { 129, "$6$saltstring",
            "$6$saltstring$FfcRCV2jf8Nifv1uVacPH9gAT6LyWSq5Z3tTdodrPrkFLgyvwgE8kYGtWlHi0Dyb0HoCoaYUrm/rqLDfbYn3X0" },
        { 256, "$6$saltstring",
            "$6$saltstring$lFyTEkiDvtqEpd8AaBY5/Y0yYHrcb6QZplB1fN4augW9PihrwKxqtOjXU//uux0FX.rwkVw1YMfgKvgQQM3LE0" },
        { 511, "$6$saltstring",
            "$6$saltstring$iKsFaYHu7MZY9M6Upz.20nm14Ml4jP8Od7dgaUt2Kov0km7yRGr6c07lGS4QNMNc9BV4ALkwxh73MrNmsssL5/" },
    };

    Sha512CryptHasher hasher;
    for (const BoundaryVector& entry : vectors) {
        const std::string key(entry.key_length, 'a');
        const std::optional<std::string> computed = Sha512CryptHasher::compute_verifier(key, entry.salt);
        ASSERT_TRUE(computed.has_value()) << "Failed for len=" << entry.key_length;
        EXPECT_EQ(*computed, entry.expected) << "Mismatch for len=" << entry.key_length;
        EXPECT_TRUE(hasher.matches(key, entry.expected)) << "matches() failed for len=" << entry.key_length;
    }

    const std::optional<std::string> rounds_1000 = Sha512CryptHasher::compute_verifier("pw", "$6$rounds=1000$salt");
    ASSERT_TRUE(rounds_1000.has_value());
    EXPECT_EQ(*rounds_1000,
        "$6$rounds=1000$salt$d7eV9s8slZkQfSpeUNlCmopaL.Tpt4XY61764aINp2KRzpE5Z1iZ0R2WyFPpdxHBQpj2PwPDM2H3NdKLRu/Ax/");
    EXPECT_TRUE(hasher.matches("pw", *rounds_1000));

    const std::optional<std::string> rounds_5000 = Sha512CryptHasher::compute_verifier("pw", "$6$rounds=5000$salt");
    ASSERT_TRUE(rounds_5000.has_value());
    EXPECT_EQ(*rounds_5000,
        "$6$rounds=5000$salt$AkOOBO38SQQ8T8Q46KuCONe.8zg41nvCDKDq7pVQd2n2hy8sf8aR3G89VY.57up0eSIa/69odCCcLT4hx7FpW/");
    EXPECT_TRUE(hasher.matches("pw", *rounds_5000));

    // Verify hash() accepts the exact 511-byte libxcrypt maximum and round-trips cleanly.
    const std::string max_secret(511, 'a');
    const std::optional<HashedSecret> hashed_max = hasher.hash(max_secret);
    ASSERT_TRUE(hashed_max.has_value());
    EXPECT_TRUE(hasher.matches(max_secret, hashed_max->hash));
}

// Vectors from Ubuntu 22.04 crypt(3) for passwords typed in Latin-1 or UTF-8.
TEST(Sha512CryptHasher, MatchesLinuxLibxcryptForBytesAboveAscii)
{
    const std::string accented = "p\xC3\xA4ssw\xF6rd\xFF\x80";
    const std::string all_ones(65, '\xFF');
    // Password, salt and the verifier crypt(3) returns.
    const std::vector<std::array<std::string, 3>> vectors {
        { accented, "$6$saltstring",
            "$6$saltstring$fcZw73KUPw55FGHi6k4WQttI5QVlUDFkfYjhN6T0g7mRaccOwZlwqH9c6N9asQvqx4vancoFCvHGfI2ymRLao1" },
        { all_ones, "$6$rounds=1000$saltstring",
            "$6$rounds=1000$saltstring$71PeuR7T1tj7UD8Nz/JWwc9ToLgVQeVJnNJtVHzRWW9sl22Aeff6KxMpqlzxrrbqSppaoOtBVmV1CH/kMoEmg1" },
    };
    Sha512CryptHasher hasher;
    for (const std::array<std::string, 3>& entry : vectors) {
        const std::optional<std::string> computed = Sha512CryptHasher::compute_verifier(entry[0], entry[1]);
        ASSERT_TRUE(computed.has_value());
        EXPECT_EQ(*computed, entry[2]);
        EXPECT_TRUE(hasher.matches(entry[0], entry[2]));
    }

    // Clearing the high bit of each byte must give another password.
    EXPECT_FALSE(hasher.matches(std::string(65, '\x7F'), vectors[1][2]));
}

TEST(Sha512CryptHasher, HandlesRawSaltEquivalence)
{
    const std::optional<std::string> from_spec = Sha512CryptHasher::compute_verifier("", "$6$rawsalt1");
    const std::optional<std::string> from_raw = Sha512CryptHasher::compute_verifier("", "rawsalt1");
    ASSERT_TRUE(from_spec.has_value());
    ASSERT_TRUE(from_raw.has_value());
    EXPECT_EQ(*from_spec, *from_raw);
    EXPECT_EQ(from_spec->rfind("$6$rawsalt1$", 0), 0U);
}

TEST(Sha512CryptHasher, HashProducesUniqueVerifiedSaltedHashes)
{
    Sha512CryptHasher hasher;
    const std::optional<HashedSecret> first = hasher.hash("CorrectHorseBatteryStaple");
    const std::optional<HashedSecret> second = hasher.hash("CorrectHorseBatteryStaple");
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(first->salt.size(), 16U);
    EXPECT_EQ(second->salt.size(), 16U);
    EXPECT_TRUE(all_crypt_b64(first->salt));
    EXPECT_TRUE(all_crypt_b64(second->salt));
    EXPECT_EQ(first->hash.size(), 106U);
    EXPECT_EQ(second->hash.size(), 106U);
    EXPECT_TRUE(all_crypt_b64(first->hash.substr(20)));
    EXPECT_NE(first->salt, second->salt);
    EXPECT_NE(first->hash, second->hash);
    EXPECT_EQ(first->hash.rfind("$6$" + first->salt + "$", 0), 0U);
    EXPECT_TRUE(hasher.matches("CorrectHorseBatteryStaple", first->hash));
    EXPECT_TRUE(hasher.matches("CorrectHorseBatteryStaple", second->hash));
    EXPECT_FALSE(hasher.matches("WrongPassword", first->hash));
}

TEST(Sha512CryptHasher, WritesTheChosenRoundsIntoTheVerifier)
{
    Sha512CryptHasher costly(20'000);
    const std::optional<HashedSecret> made = costly.hash("secret");
    ASSERT_TRUE(made);
    EXPECT_EQ(made->hash.find("$6$rounds=20000$" + made->salt + "$"), 0u) << made->hash;
    Sha512CryptHasher standard;
    EXPECT_TRUE(standard.matches("secret", made->hash));
    EXPECT_FALSE(standard.matches("Secret", made->hash));
    const std::optional<HashedSecret> plain = standard.hash("secret");
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->hash.find("rounds="), std::string::npos);
}

TEST(Sha512CryptHasher, RefusesRoundsItCouldNotVerify)
{
    EXPECT_FALSE(Sha512CryptHasher(999).hash("secret"));
    EXPECT_TRUE(Sha512CryptHasher(1'000).hash("secret"));
    EXPECT_FALSE(Sha512CryptHasher(1'000'001).hash("secret"));
}

TEST(Sha512CryptHasher, RejectsNulBytesMalformedSaltsAndNonCanonicalStoredHashes)
{
    Sha512CryptHasher hasher;
    const std::string with_nul("abc\0def", 7);
    const std::string valid_digest(86, 'a');
    EXPECT_FALSE(hasher.hash(with_nul).has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier(with_nul, "$6$salt").has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier("secret", "").has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier("secret", "$5$salt$").has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier("secret", "$6$rounds=abc$salt$").has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier("secret", "$6$rounds=$salt$").has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier("secret", "$6$rounds=1000").has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier("secret", "$6$bad!salt$").has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier("secret", "$6$1234567890123456!$").has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier("secret", "salt$extra").has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier("secret", "$6$salt\n$").has_value());

    const std::optional<HashedSecret> valid = hasher.hash("secret");
    ASSERT_TRUE(valid.has_value());
    EXPECT_FALSE(hasher.matches(with_nul, valid->hash));
    EXPECT_FALSE(hasher.matches("secret", ""));
    EXPECT_FALSE(hasher.matches("secret", "$6$salt$short"));
    std::string with_trailing_nul = valid->hash;
    with_trailing_nul.push_back('\0');
    EXPECT_FALSE(hasher.matches("secret", with_trailing_nul));
    EXPECT_FALSE(hasher.matches("secret", std::string("\0", 1) + valid->hash));
    EXPECT_FALSE(hasher.matches("secret", "$5$saltstring$svn8UoSVapNtMuq1ukKS4tPQd8iKwSMHWjl/O817G3uBnIFNjnQJuesI68u4OTLiBFdcbYEdFCoEOfaS35inz1"));
    // Non-canonical rounds, extra '$' segments, and invalid digest characters must fail immediately.
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=999999999999$salt$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=01000$salt$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=0$salt$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=10$salt$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=999$salt$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=+1000$salt$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=1000x$salt$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=999999999$salt$extra$" + std::string(86, '!')));
    EXPECT_FALSE(hasher.matches("secret", "$6$salt$" + std::string(86, '!')));
    EXPECT_FALSE(hasher.matches("secret", "$6$$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=5000$$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$12345678901234567$" + valid_digest));
    EXPECT_FALSE(hasher.matches("secret", "$6$salt$" + valid_digest + "a"));
    // Operational rounds ceiling and libxcrypt CRYPT_MAX_PASSPHRASE_SIZE (512) limit.
    EXPECT_FALSE(hasher.matches("secret", "$6$rounds=1000001$salt$" + valid_digest));
    const std::string oversized_secret(512, 'a');
    EXPECT_FALSE(hasher.hash(oversized_secret).has_value());
    EXPECT_FALSE(Sha512CryptHasher::compute_verifier(oversized_secret, "$6$salt").has_value());
    EXPECT_FALSE(hasher.matches(oversized_secret, valid->hash));
}

} // namespace
} // namespace rots::account_domain
