#pragma once

#include "DxFormat.h"

namespace dx {

bool takeDatabaseTransfer();
bool databaseTransferActive();
void releaseDatabaseTransfer();
bool setDatabaseUpdate(Kind kind, const char *url, unsigned minutes);
bool requestDatabaseUpdate(Kind kind);
void cancelDatabaseUpdate();
void tickDatabaseUpdate();
void databaseUpdateVerified(Kind kind, bool success);
const char *databaseUpdateStatus(Kind kind);
unsigned databaseUpdateInterval(Kind kind);
std::uint32_t databaseUpdateSuccess(Kind kind);
void databaseManifestUrl(Kind kind, char (&url)[240]);

} // namespace dx
