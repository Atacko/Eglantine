// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <span>
#include <openssl/err.h>

#include "core/hle/service/nfp/nfp_types.h"

typedef struct evp_mac_ctx_st EVP_MAC_CTX;

namespace Service::NFP::AmiiboCrypto {
constexpr std::size_t HMAC_DATA_START = 0x8;
constexpr std::size_t SETTINGS_START = 0x2c;
constexpr std::size_t WRITE_COUNTER_START = 0x29;
constexpr std::size_t HMAC_TAG_START = 0x1B4;
constexpr std::size_t UUID_START = 0x1D4;
constexpr std::size_t DYNAMIC_LOCK_START = 0x208;

using HmacKey = std::array<u8, 0x10>;
using DrgbOutput = std::array<u8, 0x20>;

struct HashSeed {
    u16_be magic;
    std::array<u8, 0xE> padding;
    TagUuid uid_1;
    TagUuid uid_2;
    std::array<u8, 0x20> keygen_salt;
};
static_assert(sizeof(HashSeed) == 0x40, "HashSeed is an invalid size");

struct InternalKey {
    HmacKey hmac_key;
    std::array<char, 0xE> type_string;
    u8 reserved;
    u8 magic_length;
    std::array<u8, 0x10> magic_bytes;
    std::array<u8, 0x20> xor_pad;
};
static_assert(sizeof(InternalKey) == 0x50, "InternalKey is an invalid size");
static_assert(std::is_trivially_copyable_v<InternalKey>, "InternalKey must be trivially copyable.");

struct CryptoCtx {
    std::array<char, 480> buffer;
    bool used;
    std::size_t buffer_size;
    s16 counter;
};

struct DerivedKeys {
    std::array<u8, 0x10> aes_key;
    std::array<u8, 0x10> aes_iv;
    std::array<u8, 0x10> hmac_key;
};
static_assert(sizeof(DerivedKeys) == 0x30, "DerivedKeys is an invalid size");

bool IsAmiiboValid(const EncryptedNTAG215File& ntag_file);

bool IsAmiiboValid(const NTAG215File& ntag_file);

NTAG215File NfcDataToEncodedData(const EncryptedNTAG215File& nfc_data);

EncryptedNTAG215File EncodedDataToNfcData(const NTAG215File& encoded_data);

HashSeed GetSeed(const NTAG215File& data);

std::vector<u8> GenerateInternalKey(const InternalKey& key, const HashSeed& seed);

void CryptoInit(CryptoCtx& ctx, EVP_MAC_CTX* hmac_ctx, const HmacKey& hmac_key,
                std::span<const u8> seed);

void CryptoStep(CryptoCtx& ctx, EVP_MAC_CTX* hmac_ctx, DrgbOutput& output);

DerivedKeys GenerateKey(const InternalKey& key, const NTAG215File& data);

void Cipher(const DerivedKeys& keys, const NTAG215File& in_data, NTAG215File& out_data);

bool LoadKeys(InternalKey& locked_secret, InternalKey& unfixed_info);

bool IsKeyAvailable();

bool DecodeAmiibo(const EncryptedNTAG215File& encrypted_tag_data, NTAG215File& tag_data);

bool EncodeAmiibo(const NTAG215File& tag_data, EncryptedNTAG215File& encrypted_tag_data);

}
