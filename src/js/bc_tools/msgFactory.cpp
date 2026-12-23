#include "md/md_SlashEvidence.h"
#include "md/md_attachment_data.h"
#include "msgFactory.h"
#include "msg.h"
#include "md/md_HeartBeatREQ.h"
#include "md/md_GetTxREQ.h"
#include "md/md_GetTxRSP.h"
#include "md/md_ValidateBlockRSP.h"
#include "md/md_ValidateBlockCERT.h"
#include "md/md_BlockCERT.h"

#include "md/md_TX.h"
#include "md/md_GetUserNonceREQ.h"
#include "md/md_GetUserNonceRSP.h"
// #include "md/md_LcEnvelopeREQ.h"


#include "md/md_GetNodeInfoREQ.h"
#include "md/md_GetNodesREQ.h"
#include "md/md_GetNodesRSP.h"
#include "md/md_GetNodeInfoRSP.h"
#include "md/md_GetValuesREQ.h"
#include "md/md_GetValuesRSP.h"
#include "md/md_GetContractDataREQ.h"
#include "md/md_GetContractDataRSP.h"
#include "md/md_GetContractREQ.h"
#include "md/md_GetContractRSP.h"
#include "md/md_GetStateREQ.h"
#include "md/md_GetStateRSP.h"
#include "md/md_GetAddressInfoREQ.h"
#include "md/md_GetAddressInfoRSP.h"
#include "md/md_CallViewREQ.h"
#include "md/md_CallViewRSP.h"
#include "md/md_GetGranuleREQ.h"
#include "md/md_GetGranuleRSP.h"
#include "md/md_ScanREQ.h"
#include "md/md_ScanRSP.h"
#include "md/md_UnlockRoundREQ.h"
#include "md/md_BlockStatusREQ.h"
#include "md/md_BlockDiffValidateREQ.h"
#include "md/md_PushOffer.h"
#include "md/md_TxCollection.h"
#include "md/md_BlockStart.h"
#include "md/md_Abort.h"
#include "md/md_GetRound.h"
#include "md/md_RoundJournal.h"



MsgFactory::MsgFactory()
{
    registerMsg(msgid::HeartBeatREQ, MsgData::HeartBeatREQ::construct);
    registerMsg(msgid::GetTxREQ, MsgData::GetTxREQ::construct);
    registerMsg(msgid::GetTxRSP, MsgData::GetTxRSP::construct);
    registerMsg(msgid::ValidateBlockRSP, MsgData::ValidateBlockRSP::construct);
    registerMsg(msgid::ValidateBlockCERT, MsgData::ValidateBlockCERT::construct);
    registerMsg(msgid::BlockCERT, MsgData::BlockCERT::construct);
    registerMsg(msgid::TX, MsgData::TX::construct);
    registerMsg(msgid::GetUserNonceREQ, MsgData::GetUserNonceREQ::construct);
    registerMsg(msgid::GetUserNonceRSP, MsgData::GetUserNonceRSP::construct);

    registerMsg(msgid::GetNodeInfoREQ, MsgData::GetNodeInfoREQ::construct);
    registerMsg(msgid::GetNodeInfoRSP, MsgData::GetNodeInfoRSP::construct);
    registerMsg(msgid::GetValuesREQ, MsgData::GetValuesREQ::construct);
    registerMsg(msgid::GetValuesRSP, MsgData::GetValuesRSP::construct);
    registerMsg(msgid::GetContractDataREQ, MsgData::GetContractDataREQ::construct);
    registerMsg(msgid::GetContractDataRSP, MsgData::GetContractDataRSP::construct);
    registerMsg(msgid::BlockDiffValidateREQ, MsgData::BlockDiffValidateREQ::construct);
    registerMsg(msgid::attachment_data, MsgData::attachment_data::construct);
    registerMsg(msgid::SlashEvidence, MsgData::SlashEvidence::construct);
    registerMsg(msgid::GetContractREQ, MsgData::GetContractREQ::construct);
    registerMsg(msgid::GetContractRSP, MsgData::GetContractRSP::construct);

    registerMsg(msgid::GetStateREQ, MsgData::GetStateREQ::construct);
    registerMsg(msgid::GetStateRSP, MsgData::GetStateRSP::construct);
    registerMsg(msgid::GetAddressInfoREQ, MsgData::GetAddressInfoREQ::construct);
    registerMsg(msgid::GetAddressInfoRSP, MsgData::GetAddressInfoRSP::construct);
    registerMsg(msgid::CallViewREQ, MsgData::CallViewREQ::construct);
    registerMsg(msgid::CallViewRSP, MsgData::CallViewRSP::construct);
    registerMsg(msgid::GetGranuleREQ, MsgData::GetGranuleREQ::construct);
    registerMsg(msgid::GetGranuleRSP, MsgData::GetGranuleRSP::construct);    
    registerMsg(msgid::ScanREQ, MsgData::ScanREQ::construct);
    registerMsg(msgid::ScanRSP, MsgData::ScanRSP::construct);
    registerMsg(msgid::GetNodesREQ, MsgData::GetNodesREQ::construct);
    registerMsg(msgid::GetNodesRSP, MsgData::GetNodesRSP::construct);
    registerMsg(msgid::UnlockRoundREQ, MsgData::UnlockRoundREQ::construct);
    registerMsg(msgid::BlockInfo, MsgData::BlockInfo::construct);
    registerMsg(msgid::Integer, MsgData::Integer::construct);
    registerMsg(msgid::BlockStartREQ, MsgData::BlockStartREQ::construct);
    registerMsg(msgid::BlockStartRSP, MsgData::BlockStartRSP::construct);
    registerMsg(msgid::BlockStartCERT, MsgData::BlockStartCERT::construct);
    registerMsg(msgid::PushOfferREQ, MsgData::PushOfferREQ::construct);
    registerMsg(msgid::TxCollection, MsgData::TxCollection::construct);
    registerMsg(msgid::AbortTarget, MsgData::AbortTarget::construct);
    registerMsg(msgid::AbortEvidence, MsgData::AbortEvidence::construct);
    registerMsg(msgid::AbortOffer, MsgData::AbortOffer::construct);
    registerMsg(msgid::AbortTargetRSP, MsgData::AbortTargetRSP::construct);
    registerMsg(msgid::AbortTargetCERT, MsgData::AbortTargetCERT::construct);
    registerMsg(msgid::GetRoundREQ, MsgData::GetRoundREQ::construct);
    registerMsg(msgid::RoundJournal, MsgData::RoundJournal::construct);
}
