#include "game/ModText.h"

namespace tsukuyomi::modtext {

namespace {

constexpr CatalogEntry kCatalog[] = {
#include "ModTextCatalog.inc"
};

}

std::size_t catalogSize()
{
    return sizeof(kCatalog) / sizeof(kCatalog[0]);
}

const CatalogEntry* catalogData()
{
    return kCatalog;
}

}
