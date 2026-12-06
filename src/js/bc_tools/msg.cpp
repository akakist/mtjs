#include "msg.h"
#include "blake2bHasher.h"
#include "md/md_BlockAcceptedREQ.h"


thread_local MsgFactory msgFactory;

const char *msgName(int id)
{
    switch (id)
    {
    case msgid::HeartBeatREQ:
        return "HeartBeatREQ";
    case msgid::HeartBeatRSP:
        return "HeartBeatRSP";
    case msgid::ValidateBlockREQ:
        return "ValidateBlockREQ";
    case msgid::ValidateBlockRSP:
        return "ValidateBlockRSP";
    case msgid::BlockInfo:
        return "BlockInfo";
    case msgid::BlockAcceptedREQ:
        return "BlockAcceptedREQ";
    case msgid::GetTxREQ:
        return "GetTxREQ";
    case msgid::GetTxRSP:
        return "GetTxRSP";
    // case msgid::DoHeartBeatREQ:
    //     return "DoHeartBeatREQ";
    // case msgid::ConfirmLeaderREQ:
    //     return "ConfirmLeaderREQ";
    case msgid::TX:
        return "TX";
    case msgid::attachment_data:
        return "attachment_data";
    case msgid::GetUserNonceRSP:
        return "GetUserNonceRSP";
    case msgid::GetUserNonceREQ:
        return "GetUserNonceREQ";
    // case msgid::LcEnvelopeREQ:
    //     return "LcEnvelopeREQ";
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
    // case msgid::LeaderCert: return "LeaderCert";
    case msgid::GetAddressInfoREQ: return "GetAddressInfoREQ";
    case msgid::GetAddressInfoRSP: return "GetAddressInfoRSP";
    case msgid::CallViewREQ: return "CallViewREQ";
    case msgid::CallViewRSP: return "CallViewRSP";
    case msgid::GetGranuleREQ: return "GetGranuleREQ";
    case msgid::GetGranuleRSP: return "GetGranuleRSP";    
    case msgid::UnlockRoundREQ: return "UnlockRoundREQ";
    case msgid::BlockStatusREQ: return "BlockStatusREQ";
    // case msgid::SubblockAccepted: return "SubblockAccepted";
    // case msgid::SubblockSlashed: return "SubblockSlashed";
    case msgid::Round: return "Round";
    // case msgid::Slash: return "Slash";
    case msgid::Integer: return "Integer";
    default:
        return "unknown";
    }
}
