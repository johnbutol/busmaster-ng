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
* \file      CANTransmitter.cpp
* \author    Robin G.K.
* \copyright Copyright (c) 2011, Robert Bosch Engineering and Business Solutions. All rights reserved.
*/

#pragma once
#include "CANTransmitter.h"
#include "CANTxMsgItem.h"

#include "BaseDIL_CAN.h"
#include <mmsystem.h>   // timeBeginPeriod, linked with Winmm.lib
//#include "..\DIL_Interface\DIL_Interface_extern.h"

CCANTransmitter* CCANTransmitter::m_pouCANTransmitter = nullptr;
int CCANTransmitter::m_nRefCounter = 0;

DWORD WINAPI CCANTransmitter::TransmitThread(LPVOID pVoid)
{
    CPARAM_THREADPROC* pThreadParam = (CPARAM_THREADPROC*)pVoid;
    if (pThreadParam == nullptr)
    {
        return (DWORD)-1;
    }
    CCANTransmitter* pouData = (CCANTransmitter*)pThreadParam->m_pBuffer;

    if (pouData == nullptr)
    {
        return (DWORD)-1;
    }

    bool bLoopON = true;

    // BUSMASTER-NG: sleep until the next message is due on a high resolution timer where Windows has one (Windows 10
    // 1803 or later); otherwise wait 1 ms with the system timer at its finest, which lasts 1 to 2 ms (see
    // TxElapsedTimer.h)
    CTxTicker ouTicker;
    bool bHighResolution = ouTicker.bStart();
    HANDLE ahWakeUp[2] = { pThreadParam->m_hActionEvent, ouTicker.hGetHandle() };
    if (!bHighResolution)
    {
        timeBeginPeriod(1);
    }

    while (bLoopON)
    {
        if (bHighResolution)
        {
            // sleep until the first message is due, but not for more than 5 ms: a message that is enabled or changed in
            // the meantime must not wait for the end of it
            LONGLONG llWaitTicks = CTxClock::llMsToTicks(5);
            if (pouData->m_llNextWakeUp > 0)
            {
                LONGLONG llUntilDue = pouData->m_llNextWakeUp - CTxClock::llNow();
                if (llUntilDue < llWaitTicks)
                {
                    llWaitTicks = llUntilDue;
                }
            }
            if (llWaitTicks > 0)
            {
                ouTicker.ArmOnce(CTxClock::ll100nsFromTicks(llWaitTicks));
                WaitForMultipleObjects(2, ahWakeUp, FALSE, INFINITE);
            }
            else
            {
                // already due: only look whether there is something else to do
                WaitForSingleObject(pThreadParam->m_hActionEvent, 0);
            }
        }
        else
        {
            WaitForSingleObject(pThreadParam->m_hActionEvent, 1);
        }
        switch (pThreadParam->m_unActionCode)
        {
            case INVOKE_FUNCTION:
            {
                pouData->TransmitAll();
            }
            break;

            case SUSPEND:
            {
                // nothing to send while disconnected: no need to keep the timer fast
                if (bHighResolution)
                {
                    ouTicker.Pause();
                }
                else
                {
                    timeEndPeriod(1);
                }
                WaitForSingleObject(pThreadParam->m_hActionEvent, INFINITE);
                if (!bHighResolution)
                {
                    timeBeginPeriod(1);
                }
            }
            break;

            case EXIT_THREAD:
            {
                bLoopON = false;
            }
            break;

            default:
                break;
        }
    }
    if (!bHighResolution)
    {
        timeEndPeriod(1);
    }
    SetEvent(pThreadParam->hGetExitNotifyEvent());
    return 0;
}

CCANTransmitter::CCANTransmitter()
{
    m_ulClientId = 0;
    m_pouTxDataStore = nullptr;
    m_eBusStatus = BUS_DISCONNECTED;
    m_ouTransmitThread.m_pBuffer = this;
    m_ouTransmitThread.m_hActionEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    m_llNextWakeUp = 0;
    m_bRestartSchedule = true;

}
CCANTransmitter::~CCANTransmitter()
{
    m_ouTransmitThread.bTerminateThread();
}
/**************************************************************************************
Function Name    : nGetMsgAt
Input(s)         : nIndex - Index of MsgItem; ouCANMsg - Converted CAN Msg.
Output           : S_OK - If conversion succcessful
Functionality    : Converts MsgItem at nIndex to STCAN_MSG and used during Transmission.
Member of        : CCANTransmitter
Author(s)        : Robin G.K.
Date Created     : 14.02.2016
Requirement ID   :
***************************************************************************************/
int CCANTransmitter::nGetMsgAt(int nIndex, STCAN_MSG& ouCANMsg)
{
    int hResult = S_FALSE;
    ITxMsgItem* pouMsgItem = nullptr;
    if (nullptr == m_pouTxDataStore)
    {
        return hResult;
    }
    m_pouTxDataStore->GetMsgItem(nIndex, pouMsgItem);
    if (nullptr == pouMsgItem)
    {
        return hResult;
    }
    hResult = S_OK;

    ouCANMsg.m_unMsgID = pouMsgItem->MsgDetails.nMsgId;
    ouCANMsg.m_ucEXTENDED = 0;
    if (CCANTxMsgItem::eCANEXT & pouMsgItem->MsgDetails.nMsgType)
    {
        ouCANMsg.m_ucEXTENDED = 1;
    }
    ouCANMsg.m_ucRTR = 0;
    if (CCANTxMsgItem::eCANRTR & pouMsgItem->MsgDetails.nMsgType)
    {
        ouCANMsg.m_ucRTR = 1;
    }
    // BUSMASTER-NG: CAN FD frames (up to 64 data bytes, never remote)
    ouCANMsg.m_bCANFD = (CCANTxMsgItem::eCANFD & pouMsgItem->MsgDetails.nMsgType) != 0;
    ouCANMsg.m_bBRS = ouCANMsg.m_bCANFD && (CCANTxMsgItem::eCANBRS & pouMsgItem->MsgDetails.nMsgType) != 0;
    ouCANMsg.m_bESI = false;
    if (ouCANMsg.m_bCANFD)
    {
        ouCANMsg.m_ucRTR = 0;
    }
    int nLength = CCANTxMsgItem::nValidDataLength(pouMsgItem->MsgDetails.nMsgType, pouMsgItem->MsgDetails.nDLC);
    ouCANMsg.m_ucDataLen = (unsigned char)nLength;
    ouCANMsg.m_ucChannel = pouMsgItem->MsgDetails.nChannel;
    memset(ouCANMsg.m_ucData, 0, sizeof(ouCANMsg.m_ucData));
    memcpy(ouCANMsg.m_ucData, pouMsgItem->MsgDetails.pchData, nLength);

    return hResult;
}
ITransmitter* CCANTransmitter::GetInstance()
{
    if (nullptr == m_pouCANTransmitter)
    {
        m_pouCANTransmitter = new CCANTransmitter();
    }
    m_nRefCounter++;
    return m_pouCANTransmitter;
}
void CCANTransmitter::ReleaseInstance()
{
    m_nRefCounter--;
    if (nullptr != m_pouCANTransmitter && 0 == m_nRefCounter)
    {
        delete m_pouCANTransmitter;
        m_pouCANTransmitter = nullptr;
    }
}

int CCANTransmitter::SetTxDataStore(CTxDataStore* pouTxDataStore)
{
    int hResult = S_OK;
    m_pouTxDataStore = pouTxDataStore;
    return hResult;
}
int CCANTransmitter::SetClientId(unsigned long ulClientId)
{
    int hResult = S_OK;
    m_ulClientId = ulClientId;
    return hResult;
}
int CCANTransmitter::OnBusStatusChanged(ESTATUS_BUS eBusStatus)
{
    int hResult = S_FALSE;
    m_eBusStatus = eBusStatus;

    if (BUS_CONNECTED == eBusStatus)
    {
        hResult = S_OK;
        // BUSMASTER-NG: the schedule of the messages starts from the moment of the connection
        m_bRestartSchedule = true;
        m_llNextWakeUp = 0;
        m_ouTransmitThread.m_unActionCode = INVOKE_FUNCTION;
        m_ouTransmitThread.bStartThread(TransmitThread);
        SetEvent(m_ouTransmitThread.m_hActionEvent);
    }
    else if (BUS_DISCONNECTED == eBusStatus)
    {
        hResult = S_OK;
        m_ouTransmitThread.m_unActionCode = SUSPEND;
    }
    return hResult;
}
/**************************************************************************************
Function Name    : TransmitAt
Input(s)         : nIndex - Index of the message to be transmitted. (0-Indexed)
Output           : S_OK if transmission successful, else S_FALSE.
Functionality    : Transmits message at particular index in Tx Window.
                   Used by
                   1. SendMessage in TxWindow
                   2. CCANTransmitter::TransmitAll.
Member of        : CCANTransmitter
Author(s)        : Robin G.K.
Date Created     : 14.02.2016
Requirement ID   :
***************************************************************************************/
int CCANTransmitter::TransmitAt(int nIndex)
{

    HRESULT hResult = S_FALSE;
    CBaseDIL_CAN* pouBaseDIL_CAN = nullptr;
    DIL_GetInterface(CAN, (void**)&pouBaseDIL_CAN);

    if (nullptr == pouBaseDIL_CAN)
    {
        return hResult;
    }

    STCAN_MSG ouMsg;
    if (S_OK == nGetMsgAt(nIndex, ouMsg))
    {
        hResult = pouBaseDIL_CAN->DILC_SendMsg(m_ulClientId, ouMsg);
    }

    return hResult;
}
/**************************************************************************************
Function Name    : TransmitAll
Input(s)         : -
Output           : -
Functionality    : Transmits all configured messages in Tx Window on connect.
Member of        : CCANTransmitter
Author(s)        : Robin G.K.
Date Created     : 14.02.2016
Requirement ID   :
***************************************************************************************/
int CCANTransmitter::TransmitAll()
{
    int hResult = S_FALSE;
    if (nullptr == m_pouTxDataStore)
    {
        return hResult;
    }
    hResult = S_OK;

    // BUSMASTER-NG: every message has the moment (performance counter) at which it goes out next, and it goes out when
    // that moment has come, so the time between two messages follows the clock and does not depend on how often this
    // function is called. The moment of the next one is the one just gone by plus the period, so the period does not
    // stretch; a message that is late goes out again for the periods it missed, up to three in a row, and one that is
    // later than that starts again from now. No period below what the timer can keep (see TxElapsedTimer.h).
    bool bRestart = m_bRestartSchedule;
    m_bRestartSchedule = false;
    LONGLONG llNow = CTxClock::llNow();
    LONGLONG llNextWakeUp = 0;

    int nSize = m_pouTxDataStore->GetMsgItemCount();
    ITxMsgItem* pouMsgItem = nullptr;
    for (int nCount = 0; nCount < nSize; nCount++)
    {
        m_pouTxDataStore->GetMsgItem(nCount, pouMsgItem);
        if (nullptr != pouMsgItem)
        {
            TX_DETAILS& ouTx = pouMsgItem->TxDetails;
            if (true == ouTx.m_bTimerEnabled)
            {
                int nPeriodMs = ouTx.nActualTimer;
                if (nPeriodMs < CTxTicker::nMinimumPeriodMs())
                {
                    nPeriodMs = CTxTicker::nMinimumPeriodMs();
                }
                LONGLONG llPeriod = CTxClock::llMsToTicks(nPeriodMs);
                if (bRestart || (0 == ouTx.m_llNextDueTick) || (nPeriodMs != ouTx.m_nDuePeriodMs))
                {
                    // new connection, repetition just enabled or its time changed: counts from now
                    ouTx.m_llNextDueTick = llNow + llPeriod;
                    ouTx.m_nDuePeriodMs = nPeriodMs;
                }
                int nSent = 0;
                while ((llNow >= ouTx.m_llNextDueTick) && (nSent < 3))
                {
                    TransmitAt(nCount);
                    ouTx.m_llNextDueTick += llPeriod;
                    nSent++;
                }
                if (llNow >= ouTx.m_llNextDueTick)
                {
                    ouTx.m_llNextDueTick = CTxClock::llNow() + llPeriod;
                }
                m_pouTxDataStore->SetMsgItem(nCount, pouMsgItem);
                if ((0 == llNextWakeUp) || (ouTx.m_llNextDueTick < llNextWakeUp))
                {
                    llNextWakeUp = ouTx.m_llNextDueTick;
                }
            }
            else
            {
                // counts from now when the repetition is enabled again
                ouTx.m_llNextDueTick = 0;
            }
        }
    }
    m_llNextWakeUp = llNextWakeUp;
    return hResult;
}
/**************************************************************************************
Function Name    : OnKeyPressed
Input(s)         : chKey - Key associated with the message pressed by the user
Output           : S_OK - If msg is transmitted successfully on key press, else S_FALSE.
Functionality    : Handles Transmission on Key press if Bus is connected.
Member of        : CCANTransmitter
Author(s)        : Robin G.K.
Date Created     : 14.02.2016
Requirement ID   :
***************************************************************************************/
int CCANTransmitter::OnKeyPressed(char chKey)
{
    int hResult = S_FALSE;
    if (nullptr == m_pouTxDataStore)
    {
        return hResult;
    }

    int nSize = m_pouTxDataStore->GetMsgItemCount();
    ITxMsgItem* pouMsgItem = nullptr;
    if (BUS_CONNECTED == m_eBusStatus)
    {
        for (int nCount = 0; nCount < nSize; nCount++)
        {
            pouMsgItem = nullptr;
            m_pouTxDataStore->GetMsgItem(nCount, pouMsgItem);
            if (nullptr != pouMsgItem)
            {
                if (true == pouMsgItem->TxDetails.bKeyEnabled && pouMsgItem->TxDetails.m_chKeyVal == chKey)
                {
                    hResult = S_OK;
                    TransmitAt(nCount);
                }
            }
        }
    }

    return hResult;
}