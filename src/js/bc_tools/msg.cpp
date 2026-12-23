#include "msg.h"
#include "blake2bHasher.h"


thread_local MsgFactory msgFactory;

const char *msgName(int id)
{
    switch (id)
    {
    case msgid::HeartBeatREQ:
        return "HeartBeatREQ";
    case msgid::ValidateBlockRSP:
        return "ValidateBlockRSP";
    case msgid::BlockInfo:
        return "BlockInfo";
    case msgid::ValidateBlockCERT:
        return "ValidateBlockCERT";
    case msgid::BlockCERT:
        return "BlockCERT";
    case msgid::GetTxREQ:
        return "GetTxREQ";
    case msgid::GetTxRSP:
        return "GetTxRSP";
    case msgid::TX:
        return "TX";
    case msgid::attachment_data:
        return "attachment_data";
    case msgid::GetUserNonceRSP:
        return "GetUserNonceRSP";
    case msgid::GetUserNonceREQ:
        return "GetUserNonceREQ";
    case msgid::BlockDiffValidateREQ:
        return "BlockDiffValidateREQ";
    case msgid::BlockDiffValidateRSP:
        return "BlockDiffValidateRSP";
    case msgid::GetNodesREQ: return "GetNodesREQ";
    case msgid::GetNodesRSP: return "GetNodesRSP";
    case msgid::GetNodeInfoREQ: return "GetNodeInfoREQ";
    case msgid::GetNodeInfoRSP: return "GetNodeInfoRSP";
    case msgid::GetValuesREQ: return "GetValuesREQ";
    case msgid::GetValuesRSP: return "GetValuesRSP";
    case msgid::GetContractDataREQ: return "GetContractDataREQ";
    case msgid::GetContractDataRSP: return "GetContractDataRSP";
    case msgid::GetContractREQ: return "GetContractREQ";
    case msgid::GetContractRSP: return "GetContractRSP";
    case msgid::GetStateREQ: return "GetStateREQ";
    case msgid::GetStateRSP: return "GetStateRSP";
    case msgid::GetAddressInfoREQ: return "GetAddressInfoREQ";
    case msgid::GetAddressInfoRSP: return "GetAddressInfoRSP";
    case msgid::CallViewREQ: return "CallViewREQ";
    case msgid::CallViewRSP: return "CallViewRSP";
    case msgid::GetGranuleREQ: return "GetGranuleREQ";
    case msgid::GetGranuleRSP: return "GetGranuleRSP";    
    case msgid::UnlockRoundREQ: return "UnlockRoundREQ";
    // case msgid::BlockStatusREQ: return "BlockStatusREQ";
    case msgid::Round: return "Round";
    case msgid::Integer: return "Integer";
    case msgid::BlockStartCERT: return "BlockStartCERT";
    case msgid::BlockStartREQ: return "BlockStartREQ";
    case msgid::BlockStartRSP: return "BlockStartRSP";
    case msgid::PushOfferREQ: return "PushOfferREQ";
    case msgid::TxCollection: return "TxCollection";
    case msgid::NodeSet: return "NodeSet";
    case msgid::AbortTarget: return "AbortTarget";
    case msgid::AbortEvidence: return "AbortEvidence";
    case msgid::AbortOffer: return "AbortOffer";
    case msgid::AbortTargetRSP: return "AbortTargetRSP";
    case msgid::AbortTargetCERT: return "AbortTargetCERT";
    case msgid::GetRoundREQ: return "GetRoundREQ";
    case msgid::RoundJournal: return "RoundJournal";
    default:
        return "unknown";
    }
}
