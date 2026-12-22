#pragma once
// NVS-backed configuration. Statistics and events are intentionally RAM only.

#include "app.h"

void storageBegin();
void storageLoad(Config& out);
void storageSave(const Config& in);
