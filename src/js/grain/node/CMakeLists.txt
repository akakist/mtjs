include_directories(/usr/local/include)
add_library(node-serviceS STATIC
    node.cpp
    nodeService.cpp
    sync.cpp
    hb.cpp
    client_node.cpp
    leader_node.cpp
    broadcaster.cpp
    tr_exec.cpp
    reader.cpp
    blocks.cpp
    offer.cpp
    abort.cpp
)
