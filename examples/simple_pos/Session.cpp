//
// Copyright 2018 - 2025 (C). Alex Robenko. All rights reserved.
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "Session.h"

#include "cc_ublox/message/CfgPrtUsb.h"
#include "cc_ublox/message/NavPosllhPoll.h"

#include "comms/units.h"
#include "comms/process.h"

#include <cassert>
#include <chrono>
#include <iostream>


namespace cc_ublox
{

namespace simple_pos
{

Session::Session(common::boost_wrap::io& io, const std::string& dev)
  : m_io(io),
    m_serial(io),
    m_pollTimer(io),
    m_device(dev)
{
}

Session::~Session() = default;

bool Session::start()
{
    boost::system::error_code ec;
    m_serial.open(m_device, ec);
    if (ec) {
        std::cerr << "ERROR: Failed to open " << m_device << std::endl;
        return false;
    }

    m_serial.set_option(SerialPort::baud_rate(115200));
    m_serial.set_option(SerialPort::character_size(8));
    m_serial.set_option(SerialPort::parity(SerialPort::parity::none));
    m_serial.set_option(SerialPort::stop_bits(SerialPort::stop_bits::one));
    m_serial.set_option(SerialPort::flow_control(SerialPort::flow_control::none));

    configureUbxOutput();
    sendPosPoll();
    performRead();
    return true;
}

void Session::handle(InNavPosllh& msg)
{
    std::cout << "POS: lat=" << comms::units::getDegrees<double>(msg.field_lat()) <<
        "; lon=" << comms::units::getDegrees<double>(msg.field_lon()) <<
        "; alt=" << comms::units::getMeters<double>(msg.field_height()) << std::endl;
}

void Session::handle(InMessage& msg)
{
    static_cast<void>(msg); // ignore
}

void Session::performRead()
{
    m_serial.async_read_some(
        boost::asio::buffer(m_inputBuf),
        [this](const boost::system::error_code& ec, std::size_t bytesCount)
        {
            if (ec == boost::asio::error::operation_aborted) {
                return;
            }

            if (ec) {
                std::cerr << "ERROR: read failed with message: " << ec.message() << std::endl;
                m_io.stop();
                return;
            }

            auto dataBegIter = m_inputBuf.begin();
            auto dataEndIter = dataBegIter + bytesCount;
            m_inData.insert(m_inData.end(), dataBegIter, dataEndIter);
            processInputData();
            performRead();
        });
}

void Session::processInputData()
{
    if (!m_inData.empty()) {
        auto consumed = comms::processAllWithDispatch(&m_inData[0], m_inData.size(), m_frame, *this);
        m_inData.erase(m_inData.begin(), m_inData.begin() + static_cast<std::intmax_t>(consumed));
    }
}

void Session::sendPosPoll()
{
    using OutNavPosllhPoll = cc_ublox::message::NavPosllhPoll<OutMessage>;
    sendMessage(OutNavPosllhPoll());

    m_pollTimer.expires_after(std::chrono::seconds(1));
    m_pollTimer.async_wait(
        [this](const boost::system::error_code& ec) {
            if (ec == boost::asio::error::operation_aborted) {
                return;
            }

            sendPosPoll();
        });
}

void Session::sendMessage(const OutMessage& msg)
{
    OutBuffer buf;
    buf.reserve(m_frame.length(msg)); // Reserve enough space
    auto iter = std::back_inserter(buf);
    auto es = m_frame.write(msg, iter, buf.max_size());
    if (es == comms::ErrorStatus::UpdateRequired) {
        auto* updateIter = &buf[0];
        es = m_frame.update(updateIter, buf.size());
    }
    static_cast<void>(es);
    assert(es == comms::ErrorStatus::Success); // do not expect any error

    while (!buf.empty()) {
        boost::system::error_code ec;
        auto count = m_serial.write_some(boost::asio::buffer(buf), ec);

        if (ec) {
            std::cerr << "ERROR: write failed with message: " << ec.message() << std::endl;
            m_io.stop();
            return;
        }

        buf.erase(buf.begin(), buf.begin() + static_cast<int>(count));
    }
}

void Session::configureUbxOutput()
{
    using OutCfgPrtUsb = cc_ublox::message::CfgPrtUsb<OutMessage>;

    OutCfgPrtUsb msg;
    auto& outProtoMaskField = msg.field_outProtoMask();

    using OutProtoMaskField = typename std::decay<decltype(outProtoMaskField)>::type;
    outProtoMaskField.setBitValue(OutProtoMaskField::BitIdx_outUbx, true);
    outProtoMaskField.setBitValue(OutProtoMaskField::BitIdx_outNmea, false);

    auto& inProtoMaskField = msg.field_inProtoMask();
    using InProtoMaskField = typename std::decay<decltype(inProtoMaskField)>::type;
    inProtoMaskField.setBitValue(InProtoMaskField::BitIdx_inUbx, true);
    inProtoMaskField.setBitValue(InProtoMaskField::BitIdx_inNmea, false);

    sendMessage(msg);
}

} // namespace simple_pos

} // namespace cc_ublox
