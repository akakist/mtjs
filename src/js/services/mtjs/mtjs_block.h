#pragma once
#include <quickjs.h>
#include <vector>
#include "REF.h"
#include "THASH_id.h"

namespace MsgData {
    struct ValidateBlockCERT;
    struct attachment_data;
}

void register_block_class(JSContext* ctx);

JSValue js_block_new(JSContext* ctx,
                     const REF_getter<MsgData::ValidateBlockCERT>& ba2,
                     const REF_getter<MsgData::attachment_data>& att,
                     bool finalized);
