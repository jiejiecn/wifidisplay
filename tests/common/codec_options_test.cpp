// SPDX-License-Identifier: GPL-3.0-only
#include <gtest/gtest.h>

#include <vector>

#include "ed/codec/codec_options.h"

namespace {

using namespace ed::codec;
using E = EncoderKind;
using D = DecoderKind;
using V = GpuVendor;
using Encoders = std::vector<E>;
using Decoders = std::vector<D>;
using Vendors = std::vector<V>;

TEST(CodecOptions, VendorFromPciId) {
    EXPECT_EQ(vendorFromPciId(0x10DE), V::Nvidia);
    EXPECT_EQ(vendorFromPciId(0x8086), V::Intel);
    EXPECT_EQ(vendorFromPciId(0x1002), V::Amd);
    EXPECT_EQ(vendorFromPciId(0x1022), V::Amd);
    EXPECT_EQ(vendorFromPciId(0x1414), V::Other);
    EXPECT_EQ(vendorFromPciId(0), V::Other);
}

TEST(CodecOptions, EncoderIdsRoundTrip) {
    const std::pair<E, const char*> ids[] = {{E::Auto, "auto"},          {E::Nvenc, "nvenc"},
                                             {E::Qsv, "qsv"},            {E::Amf, "amf"},
                                             {E::SystemHardware, "mft"}, {E::Software, "software"}};
    for (const auto& [kind, id] : ids) {
        EXPECT_EQ(toId(kind), id);
        EXPECT_EQ(encoderKindFromId(id), kind);
    }
}

TEST(CodecOptions, DecoderIdsRoundTrip) {
    const std::pair<D, const char*> ids[] = {
        {D::Auto, "auto"}, {D::Hardware, "hardware"}, {D::Software, "software"}};
    for (const auto& [kind, id] : ids) {
        EXPECT_EQ(toId(kind), id);
        EXPECT_EQ(decoderKindFromId(id), kind);
    }
}

TEST(CodecOptions, UnknownIdsReadAsAuto) {
    for (const char* id : {"", "NVENC", "h264", "hardware "}) {
        EXPECT_EQ(encoderKindFromId(id), E::Auto) << id;
        EXPECT_EQ(decoderKindFromId(id), D::Auto) << id;
    }
}

TEST(CodecOptions, EncodersPerVendor) {
    const struct {
        V vendor;
        E encoder;
    } cases[] = {{V::Nvidia, E::Nvenc}, {V::Intel, E::Qsv}, {V::Amd, E::Amf}};
    for (const auto& c : cases) {
        const Vendors gpu{c.vendor};
        EXPECT_EQ(availableEncoders(gpu),
                  (Encoders{E::Auto, c.encoder, E::SystemHardware, E::Software}));
        EXPECT_EQ(encoderAttemptOrder(E::Auto, gpu),
                  (Encoders{c.encoder, E::SystemHardware, E::Software}));
    }
}

TEST(CodecOptions, UnionListsInTableOrderAndTriesInEnumerationOrder) {
    const Vendors gpus{V::Intel, V::Nvidia};
    EXPECT_EQ(availableEncoders(gpus),
              (Encoders{E::Auto, E::Nvenc, E::Qsv, E::SystemHardware, E::Software}));
    EXPECT_EQ(encoderAttemptOrder(E::Auto, gpus),
              (Encoders{E::Qsv, E::Nvenc, E::SystemHardware, E::Software}));
}

TEST(CodecOptions, RepeatedVendorsAreNotDuplicated) {
    const Vendors gpus{V::Amd, V::Other, V::Amd};
    EXPECT_EQ(availableEncoders(gpus),
              (Encoders{E::Auto, E::Amf, E::SystemHardware, E::Software}));
    EXPECT_EQ(encoderAttemptOrder(E::Auto, gpus),
              (Encoders{E::Amf, E::SystemHardware, E::Software}));
}

TEST(CodecOptions, NoGpuOrUnknownGpuLeavesSoftware) {
    for (const Vendors& gpus : {Vendors{}, Vendors{V::Other}}) {
        EXPECT_EQ(availableEncoders(gpus), (Encoders{E::Auto, E::Software}));
        EXPECT_EQ(encoderAttemptOrder(E::Auto, gpus), (Encoders{E::Software}));
        EXPECT_EQ(encoderAttemptOrder(E::SystemHardware, gpus), (Encoders{E::Software}));
    }
}

TEST(CodecOptions, PreferredEncoderGoesFirstThenAutoOrder) {
    const Vendors gpus{V::Intel, V::Nvidia};
    EXPECT_EQ(encoderAttemptOrder(E::Nvenc, gpus),
              (Encoders{E::Nvenc, E::Qsv, E::SystemHardware, E::Software}));
    EXPECT_EQ(encoderAttemptOrder(E::SystemHardware, gpus),
              (Encoders{E::SystemHardware, E::Qsv, E::Nvenc, E::Software}));
    EXPECT_EQ(encoderAttemptOrder(E::Software, gpus),
              (Encoders{E::Software, E::Qsv, E::Nvenc, E::SystemHardware}));
}

TEST(CodecOptions, UnavailableEncoderBehavesAsAuto) {
    const Vendors gpus{V::Nvidia};
    EXPECT_EQ(encoderAttemptOrder(E::Amf, gpus), encoderAttemptOrder(E::Auto, gpus));
}

TEST(CodecOptions, Decoders) {
    EXPECT_EQ(availableDecoders(true), (Decoders{D::Auto, D::Hardware, D::Software}));
    EXPECT_EQ(availableDecoders(false), (Decoders{D::Auto, D::Software}));
    EXPECT_EQ(decoderAttemptOrder(D::Auto, true), (Decoders{D::Hardware, D::Software}));
    EXPECT_EQ(decoderAttemptOrder(D::Hardware, true), (Decoders{D::Hardware, D::Software}));
    EXPECT_EQ(decoderAttemptOrder(D::Software, true), (Decoders{D::Software, D::Hardware}));
    EXPECT_EQ(decoderAttemptOrder(D::Auto, false), (Decoders{D::Software}));
    EXPECT_EQ(decoderAttemptOrder(D::Hardware, false), (Decoders{D::Software}));
}

TEST(CodecOptions, Sanitize) {
    const Vendors intel{V::Intel};
    EXPECT_EQ(sanitizeEncoder(E::Qsv, intel), E::Qsv);
    EXPECT_EQ(sanitizeEncoder(E::Nvenc, intel), E::Auto);
    EXPECT_EQ(sanitizeEncoder(E::Software, {}), E::Software);
    EXPECT_EQ(sanitizeEncoder(E::SystemHardware, {}), E::Auto);
    EXPECT_EQ(sanitizeEncoder(E::Auto, {}), E::Auto);
    EXPECT_EQ(sanitizeDecoder(D::Hardware, true), D::Hardware);
    EXPECT_EQ(sanitizeDecoder(D::Hardware, false), D::Auto);
    EXPECT_EQ(sanitizeDecoder(D::Software, false), D::Software);
}

}  // namespace
