/*
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

/**
 * \file      CANopenSdoClient.h
 * \brief     SDO client: reads and writes one object of a CANopen node (CiA 301)
 *
 * Expedited and segmented transfers, on the default SDO channel (0x600 + node, 0x580 + node). Plain C++, no MFC
 * and no BUSMASTER type, so it can be tested on its own: the caller gives it the frames received and the time,
 * and sends the frames it returns.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace canopen
{

class SdoClient
{
public:
    enum class Status
    {
        Idle,           ///< nothing was asked yet
        Busy,
        Done,
        Aborted,        ///< by the node, or by this client: see abortCode
        TimedOut,       ///< the node did not answer
        NotSent         ///< a frame could not be sent
    };

    struct Result
    {
        Status   status = Status::Idle;
        bool     write = false;
        uint8_t  channel = 0;
        uint8_t  node = 0;
        uint16_t index = 0;
        uint8_t  sub = 0;
        uint32_t abortCode = 0;
        bool     abortedHere = false;       ///< Aborted by this client, not by the node
        std::vector<uint8_t> data;          ///< bytes read or written
    };

    /** Data field of a frame to send to 0x600 + node, always 8 bytes */
    struct Request
    {
        uint8_t data[8];
    };

    /** Largest object read, so that a faulty node cannot fill the memory */
    static const size_t MAX_SIZE = 1024 * 1024;

    explicit SdoClient(uint32_t timeoutMs = 1000);

    /** Start a transfer; false if one is in progress or a parameter is out of range. now is a clock in ms. */
    bool read(uint8_t channel, uint8_t node, uint16_t index, uint8_t sub, uint32_t now, std::vector<Request>& out);
    bool write(uint8_t channel, uint8_t node, uint16_t index, uint8_t sub, const std::vector<uint8_t>& data,
               uint32_t now, std::vector<Request>& out);

    /** Frame seen on the bus; the ones that are not the answer awaited are ignored */
    void frame(uint8_t channel, uint32_t id, const uint8_t* data, size_t len, uint32_t now, std::vector<Request>& out);

    /** To call from time to time: ends the transfer when the node does not answer */
    void tick(uint32_t now, std::vector<Request>& out);

    /** The last request could not be sent */
    void sendFailed();

    bool busy() const { return m_result.status == Status::Busy; }
    const Result& result() const { return m_result; }

private:
    enum class Step { Initiate, Segment };

    bool start(bool write, uint8_t channel, uint8_t node, uint16_t index, uint8_t sub, uint32_t now);
    void sendSegment(std::vector<Request>& out);
    void readSegment(std::vector<Request>& out) const;
    void abortTransfer(uint32_t code, std::vector<Request>& out);
    Request request(uint8_t command) const;     ///< command, index and sub-index, the rest at 0

    uint32_t m_timeoutMs;
    uint32_t m_lastAnswer;
    Step     m_step;
    bool     m_toggle;
    bool     m_lastSent;        ///< write: the last segment was sent
    size_t   m_offset;          ///< write: bytes sent and acknowledged
    size_t   m_segment;         ///< write: bytes of the segment sent last
    bool     m_sizeKnown;       ///< read: size announced by the node
    uint32_t m_size;
    Result   m_result;
};

/** How the value of an object is typed and shown */
enum class SdoType
{
    Automatic,      ///< read only: number of 1, 2 or 4 bytes, text or bytes, after what was received
    Unsigned8,
    Unsigned16,
    Unsigned32,
    Integer8,
    Integer16,
    Integer32,
    Real32,
    Text,
    Bytes,          ///< hexadecimal bytes, in the order of the bus
    Count
};

const char* sdoTypeName(SdoType type);

/** Converts what the user typed to the bytes to send; numbers are decimal, or hexadecimal with 0x */
bool parseSdoValue(SdoType type, const std::string& text, std::vector<uint8_t>& data, std::string& error);

/** Value as text; if the size is not the one of the type, the bytes are shown */
std::string formatSdoValue(SdoType type, const std::vector<uint8_t>& data);

/** Unsigned hexadecimal number, with or without 0x, up to max */
bool parseHex(const std::string& text, uint32_t max, uint32_t& value);

} // namespace canopen
