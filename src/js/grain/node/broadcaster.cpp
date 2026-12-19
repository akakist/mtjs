#include "nodeService.h"
#include "tools_mt.h"

void Node::Service::send_NodeMsg_direct(const REF_getter<MsgData::Base>& b, const std::string& ip)
{
    MUTEX_INSPECTOR;
    if(!b.valid() || ip.empty())
        return;
    std::string msg=b->getBuffer();
    auto signature=sign_ed(my_sk_ed,blake2b_hash(msg).container);
    sendEvent(ip, ServiceEnum::Node,
              new bcEvent::NodeMsgREQ(this_node_name, node_start_timestamp, seqId2++,
                                       signature, msg, route_t()));
}

void Node::Service::broadcast_MsgEvent_via_broadcaster(const REF_getter<MsgData::Base>& b,  const TreeNode &tree)
{
    MUTEX_INSPECTOR;
    DBG(logNode("broadcast_MsgEvent_via_broadcaster: %s",msgName(b->type)));
    std::string msg;
    if(b.valid())
        msg=b->getBuffer();
    auto signature=sign_ed(my_sk_ed,blake2b_hash(msg).container);
    sendEvent(
        ServiceEnum::BroadcasterTree,
        new bcEvent::BroadcastMessage(ServiceEnum::Node,
                                      this_node_name, node_start_timestamp, tree, seqId2++, signature,msg, ListenerBase::serviceId));

}
