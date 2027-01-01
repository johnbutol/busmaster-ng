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
 * \file      CANopenSdoClient.cpp
 * \brief     SDO client: reads and writes one object of a CANopen node (CiA 301)
 */

#include "CANopenSdoClient.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace canopen
{

namespace
{
/* Abort codes sent by this client (CiA 301) */
const uint32_t ABORT_TOGGLE        = 0x05030000;
const uint32_t ABORT_TIMEOUT       = 0x05040000;
const uint32_t ABORT_COMMAND       = 0x05040001;
const uint32_t ABORT_OUT_OF_MEMORY = 0x05040005;
const uint32_t ABORT_LENGTH        = 0x06070010;

uint32_t le(const uint8_t* p, size_t size)
{
    uint32_t value = 0;
    for (size_t i = 0; i < size; i++)
    {
        value |= (uint32_t)p[i] << (8 * i);
    }
    return value;
}

void putLe(uint8_t* p, uint32_t value, size_t size)
{
    for (size_t i = 0; i < size; i++)
    {
        p[i] = (uint8_t)(value >> (8 * i));
    }
}

std::string trim(const std::string& text)
{
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
    {
        return std::string();
    }
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

/** Size of the numbers, 0 for the other types */
size_t numberSize(SdoType type)
{
    switch (type)
    {
        case SdoType::Unsigned8:
        case SdoType::Integer8:
            return 1;
        case SdoType::Unsigned16:
        case SdoType::Integer16:
            return 2;
        case SdoType::Unsigned32:
        case SdoType::Integer32:
        case SdoType::Real32:
            return 4;
        default:
            return 0;
    }
}

std::string bytesText(const std::vector<uint8_t>& data)
{
    std::string text;
    char buffer[4];
    for (size_t i = 0; i < data.size(); i++)
    {
        sprintf(buffer, i == 0 ? "%02X" : " %02X", data[i]);
        text += buffer;
    }
    return text;
}

/** Text without its final zeros; false if it has a character that cannot be shown */
bool printableText(const std::vector<uint8_t>& data, std::string& text)
{
    size_t size = data.size();
    while (size > 0 && data[size - 1] == 0)
    {
        size--;
    }
    text.clear();
    for (size_t i = 0; i < size; i++)
    {
        if (data[i] < 0x20 || data[i] == 0x7F)
        {
            return false;
        }
        text += (char)data[i];
    }
    return size > 0;
}
}

/* ---------------------------------------------------------------------------------------------- transfers */

SdoClient::SdoClient(uint32_t timeoutMs)
    : m_timeoutMs(timeoutMs)
    , m_lastAnswer(0)
    , m_step(Step::Initiate)
    , m_toggle(false)
    , m_lastSent(false)
    , m_offset(0)
    , m_segment(0)
    , m_sizeKnown(false)
    , m_size(0)
{
}

SdoClient::Request SdoClient::request(uint8_t command) const
{
    Request r;
    memset(r.data, 0, sizeof(r.data));
    r.data[0] = command;
    putLe(r.data + 1, m_result.index, 2);
    r.data[3] = m_result.sub;
    return r;
}

bool SdoClient::start(bool write, uint8_t channel, uint8_t node, uint16_t index, uint8_t sub, uint32_t now)
{
    if (busy() || node < 1 || node > 127)
    {
        return false;
    }
    m_result = Result();
    m_result.status = Status::Busy;
    m_result.write = write;
    m_result.channel = channel;
    m_result.node = node;
    m_result.index = index;
    m_result.sub = sub;
    m_lastAnswer = now;
    m_step = Step::Initiate;
    m_toggle = false;
    m_lastSent = false;
    m_offset = 0;
    m_segment = 0;
    m_sizeKnown = false;
    m_size = 0;
    return true;
}

bool SdoClient::read(uint8_t channel, uint8_t node, uint16_t index, uint8_t sub, uint32_t now, std::vector<Request>& out)
{
    if (!start(false, channel, node, index, sub, now))
    {
        return false;
    }
    out.push_back(request(0x40));
    return true;
}

bool SdoClient::write(uint8_t channel, uint8_t node, uint16_t index, uint8_t sub, const std::vector<uint8_t>& data,
                      uint32_t now, std::vector<Request>& out)
{
    if (data.empty() || data.size() > MAX_SIZE || !start(true, channel, node, index, sub, now))
    {
        return false;
    }
    m_result.data = data;
    if (data.size() <= 4)
    {
        /* expedited, with the number of bytes */
        Request r = request((uint8_t)(0x23 | ((4 - data.size()) << 2)));
        memcpy(r.data + 4, data.data(), data.size());
        out.push_back(r);
        m_lastSent = true;
    }
    else
    {
        Request r = request(0x21);
        putLe(r.data + 4, (uint32_t)data.size(), 4);
        out.push_back(r);
    }
    return true;
}

void SdoClient::sendSegment(std::vector<Request>& out)
{
    const size_t left = m_result.data.size() - m_offset;
    m_segment = left < 7 ? left : 7;
    m_lastSent = m_segment == left;
    Request r;
    memset(r.data, 0, sizeof(r.data));
    r.data[0] = (uint8_t)((m_toggle ? 0x10 : 0) | ((7 - m_segment) << 1) | (m_lastSent ? 1 : 0));
    memcpy(r.data + 1, m_result.data.data() + m_offset, m_segment);
    out.push_back(r);
}

void SdoClient::readSegment(std::vector<Request>& out) const
{
    Request r;
    memset(r.data, 0, sizeof(r.data));
    r.data[0] = (uint8_t)(0x60 | (m_toggle ? 0x10 : 0));
    out.push_back(r);
}

void SdoClient::abortTransfer(uint32_t code, std::vector<Request>& out)
{
    Request r = request(0x80);
    putLe(r.data + 4, code, 4);
    out.push_back(r);
    m_result.status = Status::Aborted;
    m_result.abortCode = code;
    m_result.abortedHere = true;
}

void SdoClient::frame(uint8_t channel, uint32_t id, const uint8_t* data, size_t len, uint32_t now,
                      std::vector<Request>& out)
{
    if (!busy() || channel != m_result.channel || id != 0x580u + m_result.node || len != 8)
    {
        return;
    }
    const uint8_t command = data[0];
    const uint8_t scs = command >> 5;
    const bool sameObject = le(data + 1, 2) == m_result.index && data[3] == m_result.sub;

    if (scs == 4)
    {
        /* the abort of another client's transfer is for another object */
        if (sameObject)
        {
            m_result.status = Status::Aborted;
            m_result.abortCode = le(data + 4, 4);
        }
        return;
    }

    if (m_step == Step::Initiate)
    {
        if (!sameObject)
        {
            return;     // answer to another client
        }
        m_lastAnswer = now;
        if (m_result.write)
        {
            if (scs != 3)
            {
                abortTransfer(ABORT_COMMAND, out);
            }
            else if (m_lastSent)
            {
                m_result.status = Status::Done;
            }
            else
            {
                m_step = Step::Segment;
                sendSegment(out);
            }
            return;
        }
        if (scs != 2)
        {
            abortTransfer(ABORT_COMMAND, out);
            return;
        }
        const bool sizeGiven = (command & 0x01) != 0;
        if (command & 0x02)
        {
            /* expedited: 4 bytes when the node does not give the size */
            const size_t size = sizeGiven ? 4 - ((command >> 2) & 3) : 4;
            m_result.data.assign(data + 4, data + 4 + size);
            m_result.status = Status::Done;
            return;
        }
        m_sizeKnown = sizeGiven;
        m_size = sizeGiven ? le(data + 4, 4) : 0;
        if (m_size > MAX_SIZE)
        {
            abortTransfer(ABORT_OUT_OF_MEMORY, out);
            return;
        }
        m_step = Step::Segment;
        readSegment(out);
        return;
    }

    if (scs != (m_result.write ? 1 : 0))
    {
        abortTransfer(ABORT_COMMAND, out);
        return;
    }
    if (((command & 0x10) != 0) != m_toggle)
    {
        abortTransfer(ABORT_TOGGLE, out);
        return;
    }
    m_lastAnswer = now;
    m_toggle = !m_toggle;
    if (m_result.write)
    {
        m_offset += m_segment;
        if (m_lastSent)
        {
            m_result.status = Status::Done;
        }
        else
        {
            sendSegment(out);
        }
        return;
    }
    const size_t size = 7 - ((command >> 1) & 7);
    m_result.data.insert(m_result.data.end(), data + 1, data + 1 + size);
    const bool last = (command & 0x01) != 0;
    if (m_sizeKnown && (m_result.data.size() > m_size || (last && m_result.data.size() != m_size)))
    {
        abortTransfer(ABORT_LENGTH, out);
    }
    else if (last)
    {
        m_result.status = Status::Done;
    }
    else if (m_result.data.size() > MAX_SIZE)
    {
        abortTransfer(ABORT_OUT_OF_MEMORY, out);
    }
    else
    {
        readSegment(out);
    }
}

void SdoClient::tick(uint32_t now, std::vector<Request>& out)
{
    if (busy() && now - m_lastAnswer >= m_timeoutMs)
    {
        /* the node is told, in case it is only slow */
        abortTransfer(ABORT_TIMEOUT, out);
        m_result.status = Status::TimedOut;
    }
}

void SdoClient::sendFailed()
{
    if (busy())
    {
        m_result.status = Status::NotSent;
    }
}

/* ------------------------------------------------------------------------------------------------- values */

const char* sdoTypeName(SdoType type)
{
    switch (type)
    {
        case SdoType::Automatic:  return "Automatic";
        case SdoType::Unsigned8:  return "UNSIGNED8";
        case SdoType::Unsigned16: return "UNSIGNED16";
        case SdoType::Unsigned32: return "UNSIGNED32";
        case SdoType::Integer8:   return "INTEGER8";
        case SdoType::Integer16:  return "INTEGER16";
        case SdoType::Integer32:  return "INTEGER32";
        case SdoType::Real32:     return "REAL32";
        case SdoType::Text:       return "Text";
        case SdoType::Bytes:      return "Hex bytes";
        default:                  return "";
    }
}

bool parseHex(const std::string& text, uint32_t max, uint32_t& value)
{
    std::string digits = trim(text);
    if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X'))
    {
        digits.erase(0, 2);
    }
    if (digits.empty() || digits.size() > 8 || digits.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
    {
        return false;
    }
    value = (uint32_t)strtoul(digits.c_str(), nullptr, 16);
    return value <= max;
}

bool parseSdoValue(SdoType type, const std::string& text, std::vector<uint8_t>& data, std::string& error)
{
    data.clear();
    const std::string value = trim(text);
    if (type == SdoType::Automatic)
    {
        error = "Choose the type of the value to write.";
        return false;
    }
    if (type == SdoType::Text)
    {
        data.assign(text.begin(), text.end());
        error = "Type the text to write.";
        return !data.empty();
    }
    if (type == SdoType::Bytes)
    {
        error = "Type the bytes in hexadecimal, for example 01 A0 FF.";
        std::string digits;
        for (size_t i = 0; i < value.size(); i++)
        {
            if (value[i] == ' ')
            {
                /* a space only between whole bytes */
                if (digits.size() % 2 != 0)
                {
                    return false;
                }
                continue;
            }
            if (!isxdigit((unsigned char)value[i]))
            {
                return false;
            }
            digits += value[i];
        }
        if (digits.empty() || digits.size() % 2 != 0)
        {
            return false;
        }
        for (size_t i = 0; i < digits.size(); i += 2)
        {
            data.push_back((uint8_t)strtoul(digits.substr(i, 2).c_str(), nullptr, 16));
        }
        return true;
    }

    const size_t size = numberSize(type);
    data.resize(size);
    char* end = nullptr;
    if (type == SdoType::Real32)
    {
        const double number = strtod(value.c_str(), &end);
        const float real = (float)number;
        if (value.empty() || *end != 0 || number - number != 0 || real - real != 0)
        {
            error = "Type a number, for example 1.5.";
            data.clear();
            return false;
        }
        uint32_t bits = 0;
        memcpy(&bits, &real, sizeof(bits));
        putLe(data.data(), bits, size);
        return true;
    }

    /* hexadecimal gives the bits, so 0xFFFF is accepted for an INTEGER16 */
    const bool isSigned = type == SdoType::Integer8 || type == SdoType::Integer16 || type == SdoType::Integer32;
    const bool isHex = value.size() > 2 && value[0] == '0' && (value[1] == 'x' || value[1] == 'X');
    const long long full = 1LL << (8 * size);
    const long long low = isSigned && !isHex ? -(full / 2) : 0;
    const long long high = isSigned && !isHex ? full / 2 - 1 : full - 1;
    errno = 0;
    const long long number = strtoll(value.c_str(), &end, isHex ? 16 : 10);
    if (value.empty() || *end != 0 || errno != 0 || number < low || number > high)
    {
        char buffer[120];
        sprintf(buffer, "Type a number from %.0f to %.0f, or a hexadecimal one with 0x.", (double)low, (double)high);
        error = buffer;
        data.clear();
        return false;
    }
    putLe(data.data(), (uint32_t)number, size);
    return true;
}

std::string formatSdoValue(SdoType type, const std::vector<uint8_t>& data)
{
    if (data.empty())
    {
        return "(empty)";
    }
    char buffer[80];
    std::string text;
    if (type == SdoType::Text)
    {
        return printableText(data, text) ? text : bytesText(data);
    }
    if (type == SdoType::Automatic)
    {
        if (data.size() > 4)
        {
            return printableText(data, text) ? text : bytesText(data);
        }
        if (data.size() == 3)
        {
            return bytesText(data);
        }
        type = data.size() == 1 ? SdoType::Unsigned8 : data.size() == 2 ? SdoType::Unsigned16 : SdoType::Unsigned32;
    }
    const size_t size = numberSize(type);
    if (size == 0 || size != data.size())
    {
        return bytesText(data);
    }
    const uint32_t bits = le(data.data(), size);
    if (type == SdoType::Real32)
    {
        float real = 0;
        memcpy(&real, &bits, sizeof(real));
        sprintf(buffer, "%.9g", real);
        return buffer;
    }
    long number = 0;
    switch (type)
    {
        case SdoType::Integer8:  number = (int8_t)bits;  break;
        case SdoType::Integer16: number = (int16_t)bits; break;
        case SdoType::Integer32: number = (int32_t)bits; break;
        default:
            sprintf(buffer, "%lu (0x%0*lX)", (unsigned long)bits, (int)(2 * size), (unsigned long)bits);
            return buffer;
    }
    sprintf(buffer, "%ld (0x%0*lX)", number, (int)(2 * size), (unsigned long)bits);
    return buffer;
}

} // namespace canopen
