#pragma once
#include <ioBuffer.h>
#include <blake2bHasher.h>
#include "msgFactory.h"
// #include "msg.h"
extern thread_local MsgFactory msgFactory;
const char* msgName(int id);

struct instruction_report
{
    int err_code;
    std::string err_str;
    std::vector<std::string>  logMsgs;
    void update(Blake2bHasher &h) const
    {
        h.update(std::to_string(err_code));
        h.update(err_str);
        for(auto &s: logMsgs)
            h.update(s);
    }
};

inline outBuffer & operator<< (outBuffer& b,const instruction_report &s)
{
    b<<s.err_code<<s.err_str<<s.logMsgs;
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  instruction_report &s)
{
    b>>s.err_code>>s.err_str>>s.logMsgs;
    return b;
}
struct transaction_report
{
    int err_code;
    std::string err_str;
    std::map<int, instruction_report> instruction_reports;
    void update(Blake2bHasher &h) const
    {
        h.update(std::to_string(err_code));
        h.update(err_str);
        for(auto& z: instruction_reports)
        {
            z.second.update(h);
        }
    }
};
inline outBuffer & operator<< (outBuffer& b,const transaction_report &s)
{
    b<<s.err_code<<s.err_str<<s.instruction_reports;
    return b;
}
inline inBuffer & operator>> (inBuffer& b,  transaction_report &s)
{
    b>>s.err_code>>s.err_str>>s.instruction_reports;
    return b;
}


namespace msgid
{
    enum MSG_ID
    {
        HeartBeatREQ,
        ValidateBlockRSP,ValidateBlockCERT,
        BlockInfo,
        GetTxREQ,GetTxRSP,
        TX,
        attachment_data,
        GetUserNonceREQ, GetUserNonceRSP,


        BlockDiffValidateREQ, BlockDiffValidateRSP,
        GetNodeInfoREQ, GetNodeInfoRSP,
        GetValuesREQ, GetValuesRSP,
        GetContractDataREQ, GetContractDataRSP,
        GetContractREQ, GetContractRSP,
        GetStateREQ, GetStateRSP,
        GetAddressInfoREQ, GetAddressInfoRSP,
        CallViewREQ, CallViewRSP,
        GetGranuleREQ, GetGranuleRSP,
        ScanREQ, ScanRSP,
        GetNodesREQ, GetNodesRSP,
        UnlockRoundREQ,
        Round=49,
        Integer=51,
        BlockStartREQ,BlockStartRSP,BlockStartCERT,
        PushOfferREQ,
        PushOfferRSP,
        PushOfferCERT,
        TxCollection,
        NodeSet,
        SlashEvidence,
        AbortTarget,
        AbortEvidence,
        AbortOffer,
        AbortTargetRSP,
        AbortTargetCERT,
    };

}
