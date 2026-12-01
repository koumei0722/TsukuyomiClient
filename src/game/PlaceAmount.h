#pragma once

namespace tsukuyomi::placeamount {

void setNext(int items);
void clear();

bool available();
void markAvailable();

bool apply(void* amount);
bool failed();

}
