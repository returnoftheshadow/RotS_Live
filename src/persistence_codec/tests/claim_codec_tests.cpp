#include "rots/persistence_codec/player_codec.h"
#include <gtest/gtest.h>
#include <string>

namespace rots::persistence_codec {
namespace {
    using persistence_dto::ClaimRecord;
    using Method = ClaimRecord::Method;

    // Returns a claim that a player proves with a password.
    ClaimRecord password_claim()
    {
        ClaimRecord claim;
        claim.persistent_id = domain_ids::PersistentId { 4242u };
        claim.method = Method::LEGACY_PASSWORD;
        claim.password_hash = "$6$rounds=20000$salt$verifier";
        return claim;
    }

    TEST(ClaimCodec, KeepsEveryFieldOfAPasswordClaim)
    {
        const ClaimRecord claim = password_claim();
        const Result<std::string> encoded = encode_claim(claim);
        ASSERT_TRUE(encoded);
        const std::string& encoded_text = *encoded.value();
        const Result<ClaimRecord> decoded = decode_claim(encoded_text);
        ASSERT_TRUE(decoded) << encoded_text;
        const ClaimRecord& decoded_claim = *decoded.value();
        EXPECT_EQ(decoded_claim.persistent_id.value(), 4242u);
        EXPECT_EQ(decoded_claim.method, Method::LEGACY_PASSWORD);
        EXPECT_EQ(decoded_claim.password_hash, "$6$rounds=20000$salt$verifier");
        const Result<std::string> rewritten = encode_claim(decoded_claim);
        ASSERT_TRUE(rewritten);
        EXPECT_EQ(*rewritten.value(), encoded_text);
    }

    TEST(ClaimCodec, WritesAStaffClaimByDefault)
    {
        ClaimRecord claim;
        claim.persistent_id = domain_ids::PersistentId { 7u };
        const Result<std::string> encoded = encode_claim(claim);
        ASSERT_TRUE(encoded);
        const std::string& encoded_text = *encoded.value();
        const std::size_t method_position = encoded_text.find("staff_only");
        EXPECT_NE(method_position, std::string::npos) << encoded_text;
        const Result<ClaimRecord> decoded = decode_claim(encoded_text);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(decoded.value()->method, Method::STAFF_ONLY);
        EXPECT_TRUE(decoded.value()->password_hash.empty());
    }

    TEST(ClaimCodec, RefusesToWriteAClaimWhoseMethodAndVerifierDisagree)
    {
        ClaimRecord claim = password_claim();
        claim.password_hash.clear();
        EXPECT_FALSE(encode_claim(claim));

        claim.password_hash = "plaintext";
        EXPECT_FALSE(encode_claim(claim));

        claim = password_claim();
        claim.method = Method::STAFF_ONLY;
        EXPECT_FALSE(encode_claim(claim));

        claim = password_claim();
        claim.persistent_id = domain_ids::PersistentId { 0u };
        EXPECT_FALSE(encode_claim(claim));
    }

    TEST(ClaimCodec, RefusesDocumentsThatCouldBeClaimedWrongly)
    {
        const std::string hash = R"("password_hash":"$6$salt$verifier")";
        const std::string none = R"("password_hash":"")";
        const std::string start = R"({"version":1,"persistent_id":5,"method":)";
        EXPECT_TRUE(decode_claim(start + R"("legacy_password",)" + hash + "}"));
        EXPECT_TRUE(decode_claim(start + R"("staff_only",)" + none + "}"));
        EXPECT_FALSE(decode_claim(start + R"("legacy_password",)" + none + "}"));
        EXPECT_FALSE(decode_claim(start + R"("staff_only",)" + hash + "}"));
        EXPECT_FALSE(decode_claim(start + R"("anyone",)" + hash + "}"));
        EXPECT_FALSE(decode_claim(start + R"("staff_only"})"));
        EXPECT_FALSE(decode_claim(
            R"({"version":2,"persistent_id":5,"method":"staff_only","password_hash":""})"));
        EXPECT_FALSE(decode_claim(
            R"({"version":1,"persistent_id":0,"method":"staff_only","password_hash":""})"));
        EXPECT_FALSE(decode_claim("{"));
    }
} // namespace
} // namespace rots::persistence_codec
