/**
 * \file      CANopenSdoClientTest.cpp
 * \brief     Test of the SDO client against a small SDO server written after CiA 301
 *
 * g++ -std=c++11 -Wall -Wextra -I.. CANopenSdoClientTest.cpp ../CANopenSdoClient.cpp -o sdotest && ./sdotest
 */

#include "CANopenSdoClient.h"

#include <cstdio>
#include <cstring>
#include <map>

using namespace canopen;
typedef std::vector<uint8_t> Bytes;
typedef std::vector<SdoClient::Request> Requests;

static int g_checks = 0;
static int g_failures = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failures++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

/** Server of one object, segmented above 4 bytes */
struct Server
{
    Bytes value;
    bool upload = false, toggle = false;
    size_t offset = 0, expected = 0;
    Bytes received;

    Bytes answer(const uint8_t* q)
    {
        Bytes a(8, 0);
        const int ccs = q[0] >> 5;
        if (ccs == 2 || ccs == 1) memcpy(&a[1], q + 1, 3);
        if (ccs == 2)
        {
            toggle = false; offset = 0;
            if (value.size() <= 4)
            {
                a[0] = (uint8_t)(0x43 | ((4 - value.size()) << 2));
                memcpy(&a[4], value.data(), value.size());
            }
            else { a[0] = 0x41; a[4] = (uint8_t)value.size(); a[5] = (uint8_t)(value.size() >> 8); }
        }
        else if (ccs == 3)
        {
            CHECK(((q[0] & 0x10) != 0) == toggle);
            const size_t n = value.size() - offset < 7 ? value.size() - offset : 7;
            memcpy(&a[1], value.data() + offset, n);
            offset += n;
            a[0] = (uint8_t)((toggle ? 0x10 : 0) | ((7 - n) << 1) | (offset == value.size() ? 1 : 0));
            toggle = !toggle;
        }
        else if (ccs == 1)
        {
            a[0] = 0x60; received.clear(); toggle = false;
            if (q[0] & 2) value.assign(q + 4, q + 8 - ((q[0] >> 2) & 3));
            else expected = q[4] | (q[5] << 8);
        }
        else if (ccs == 0)
        {
            CHECK(((q[0] & 0x10) != 0) == toggle);
            received.insert(received.end(), q + 1, q + 8 - ((q[0] >> 1) & 7));
            a[0] = (uint8_t)(0x20 | (toggle ? 0x10 : 0));
            toggle = !toggle;
            if (q[0] & 1) { CHECK(received.size() == expected); value = received; }
        }
        return a;
    }
};

static void run(SdoClient& c, Server& s, Requests& out)
{
    for (int i = 0; i < 1000 && c.busy() && !out.empty(); i++)
    {
        const Bytes a = s.answer(out[0].data);
        out.clear();
        c.frame(1, 0x5AA, a.data(), a.size(), 0, out);
    }
}

static Bytes bytes(const char* text)
{
    Bytes b; std::string e;
    CHECK(parseSdoValue(SdoType::Bytes, text, b, e));
    return b;
}

int main()
{
    /* every size, read and written */
    for (size_t size = 1; size <= 300; size++)
    {
        Bytes v;
        for (size_t i = 0; i < size; i++) v.push_back((uint8_t)(i * 7 + size));
        SdoClient c; Server s; Requests out;
        s.value = v;
        CHECK(c.read(1, 0x2A, 0x1008, 0, 0, out));
        run(c, s, out);
        CHECK(c.result().status == SdoClient::Status::Done && c.result().data == v);
        CHECK(out.empty());
        s.value.clear();
        CHECK(c.write(1, 0x2A, 0x2000, 5, v, 0, out));
        run(c, s, out);
        CHECK(c.result().status == SdoClient::Status::Done && s.value == v);
    }

    /* exact bytes of the requests */
    {
        SdoClient c; Requests out;
        CHECK(c.read(1, 0x2A, 0x1008, 2, 0, out));
        CHECK(!memcmp(out[0].data, "\x40\x08\x10\x02\0\0\0\0", 8));
        CHECK(!c.read(1, 0x2A, 0x1008, 2, 0, out));        // one at a time
        /* segmented: 0x41, 6 bytes, then one segment "TEST" 02 09 */
        out.clear();
        c.frame(1, 0x5AA, bytes("41 08 10 02 06 00 00 00").data(), 8, 0, out);
        CHECK(out.size() == 1 && !memcmp(out[0].data, "\x60\0\0\0\0\0\0\0", 8));
        out.clear();
        c.frame(1, 0x5AA, bytes("03 54 45 53 54 02 09 00").data(), 8, 0, out);
        CHECK(c.result().status == SdoClient::Status::Done && c.result().data == bytes("54 45 53 54 02 09"));
    }
    {
        SdoClient c; Requests out;
        CHECK(c.write(1, 5, 0x1017, 0, bytes("E8 03"), 0, out));
        CHECK(!memcmp(out[0].data, "\x2B\x17\x10\0\xE8\x03\0\0", 8));
    }

    /* what must be ignored, then the abort of the node */
    {
        SdoClient c; Requests out;
        c.read(1, 5, 0x2000, 1, 0, out); out.clear();
        const Bytes ok = bytes("4F 00 20 01 2A 00 00 00");
        c.frame(2, 0x585, ok.data(), 8, 0, out);           // other channel
        c.frame(1, 0x586, ok.data(), 8, 0, out);           // other node
        c.frame(1, 0x585, ok.data(), 7, 0, out);           // too short
        c.frame(1, 0x585, bytes("4F 01 20 01 2A 00 00 00").data(), 8, 0, out);     // other object
        CHECK(c.busy() && out.empty());
        c.frame(1, 0x585, bytes("80 00 20 01 00 00 02 06").data(), 8, 0, out);
        CHECK(c.result().status == SdoClient::Status::Aborted && c.result().abortCode == 0x06020000 && !c.result().abortedHere);
        CHECK(out.empty());
    }

    /* wrong toggle, wrong length, wrong command */
    {
        SdoClient c; Requests out;
        c.read(1, 5, 0x1008, 0, 0, out); out.clear();
        c.frame(1, 0x585, bytes("41 08 10 00 0A 00 00 00").data(), 8, 0, out); out.clear();
        c.frame(1, 0x585, bytes("10 31 32 33 34 35 36 37").data(), 8, 0, out);
        CHECK(c.result().abortCode == 0x05030000 && c.result().abortedHere);
        CHECK(out.size() == 1 && !memcmp(out[0].data, "\x80\x08\x10\0\0\0\x03\x05", 8));
        out.clear(); c.read(1, 5, 0x1008, 0, 0, out); out.clear();
        c.frame(1, 0x585, bytes("41 08 10 00 0A 00 00 00").data(), 8, 0, out); out.clear();
        c.frame(1, 0x585, bytes("01 31 32 33 34 35 36 37").data(), 8, 0, out);
        CHECK(c.result().abortCode == 0x06070010);
        out.clear(); c.read(1, 5, 0x1008, 0, 0, out); out.clear();
        c.frame(1, 0x585, bytes("60 08 10 00 00 00 00 00").data(), 8, 0, out);
        CHECK(c.result().abortCode == 0x05040001);
        out.clear(); c.read(1, 5, 0x1008, 0, 0, out); out.clear();
        c.frame(1, 0x585, bytes("41 08 10 00 FF FF FF FF").data(), 8, 0, out);
        CHECK(c.result().abortCode == 0x05040005);
    }

    /* no answer, also when the clock wraps; send failure */
    {
        SdoClient c(1000); Requests out;
        c.read(1, 5, 0x1000, 0, 0xFFFFFF00u, out); out.clear();
        c.tick(0xFFFFFF00u + 999, out); CHECK(c.busy() && out.empty());
        c.tick(0xFFFFFF00u + 1000, out);
        CHECK(c.result().status == SdoClient::Status::TimedOut && out.size() == 1 && out[0].data[0] == 0x80);
        CHECK(c.read(1, 5, 0x1000, 0, 0, out));
        c.sendFailed(); CHECK(c.result().status == SdoClient::Status::NotSent);
        CHECK(!c.read(1, 0, 0x1000, 0, 0, out)); CHECK(!c.read(1, 128, 0x1000, 0, 0, out));
        CHECK(!c.write(1, 5, 0x1000, 0, Bytes(), 0, out));
    }

    /* values */
    {
        Bytes d; std::string e; uint32_t v = 0;
        struct { SdoType t; const char* in; const char* hex; } good[] = {
            { SdoType::Unsigned8, "255", "FF" }, { SdoType::Unsigned16, "0x1234", "34 12" },
            { SdoType::Unsigned32, "4294967295", "FF FF FF FF" }, { SdoType::Integer8, "-128", "80" },
            { SdoType::Integer16, "-300", "D4 FE" }, { SdoType::Integer16, "0xFFFF", "FF FF" },
            { SdoType::Integer32, " -2147483648 ", "00 00 00 80" }, { SdoType::Real32, "1.5", "00 00 C0 3F" },
            { SdoType::Text, "ab", "61 62" }, { SdoType::Bytes, "01A0 ff", "01 A0 FF" } };
        for (auto& g : good) { CHECK(parseSdoValue(g.t, g.in, d, e)); CHECK(d == bytes(g.hex)); }
        struct { SdoType t; const char* in; } bad[] = {
            { SdoType::Automatic, "1" }, { SdoType::Unsigned8, "256" }, { SdoType::Unsigned8, "-1" }, { SdoType::Unsigned8, "" },
            { SdoType::Unsigned8, "1 2" }, { SdoType::Integer8, "128" }, { SdoType::Integer8, "0x100" }, { SdoType::Unsigned16, "12h" },
            { SdoType::Unsigned32, "99999999999999999999" }, { SdoType::Unsigned16, "0x" }, { SdoType::Real32, "1e60" }, { SdoType::Real32, "nan" },
            { SdoType::Real32, "" }, { SdoType::Text, "" }, { SdoType::Bytes, "1" }, { SdoType::Bytes, "1 2" }, { SdoType::Bytes, "0x12" } };
        for (auto& b : bad) { e.clear(); CHECK(!parseSdoValue(b.t, b.in, d, e)); CHECK(!e.empty()); }
        CHECK(formatSdoValue(SdoType::Automatic, bytes("D4 FE")) == "65236 (0xFED4)");
        CHECK(formatSdoValue(SdoType::Integer16, bytes("D4 FE")) == "-300 (0xFED4)");
        CHECK(formatSdoValue(SdoType::Integer16, bytes("D4")) == "D4");
        CHECK(formatSdoValue(SdoType::Real32, bytes("00 00 C0 3F")) == "1.5");
        CHECK(formatSdoValue(SdoType::Automatic, bytes("54 45 53 54 31 00")) == "TEST1");
        CHECK(formatSdoValue(SdoType::Automatic, bytes("54 45 53 54 02 09")) == "54 45 53 54 02 09");
        CHECK(parseHex("0x6040", 0xFFFF, v) && v == 0x6040); CHECK(parseHex("2a", 0x7F, v) && v == 0x2A);
        CHECK(!parseHex("10000", 0xFFFF, v)); CHECK(!parseHex("", 0xFFFF, v)); CHECK(!parseHex("0x", 0xFFFF, v)); CHECK(!parseHex("5G", 0xFFFF, v));
    }
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
