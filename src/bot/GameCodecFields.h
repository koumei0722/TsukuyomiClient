#pragma once
#include "BotSignatures.h"
#include "BotProtocol.h"
#include "memory/Memory.h"
#include <optional>
#include <Windows.h>
namespace tsukuyomi::bot::gamecodec::detail {
struct Fields {
    std::uint32_t rpLkStride;
    std::uint32_t tcLcN, tcLcS, tcScB, tcScD, tcScV, tcScSt, tcScDy, tcScDz;
    std::uint32_t tcScR, rpMaF, rpMaP, rpMaY, rpMaZ, rpMaRx, rpMaRy, rpMaRh;
    std::uint32_t rpLeT, rpLeX, rpLeY, rpLeZ, rpLeD, tcUbX, tcUbY, tcUbZ;
    std::uint32_t tcUbR, tcUbL, rpAaT, rpAaA, rpAaM, rpAaL, rpAdT, tcLcC2;
    std::uint32_t tcLcU2, tcScC, tcScS, tcScId, tcScIh, rpAaP2, rpAaV2, rpAaRot2;
    std::uint32_t rpAaH2, rpAaBy2, rpMdF0, rpMdF1, rpMdX, rpMdY, rpMdZ, rpMdP;
    std::uint32_t rpMdR, rpMdH, rpMdT, rpTxL, rpTxK, rpTxV, tcScDx, rpTxB;
    std::uint32_t rpTxM0, rpTxM1, rpTxM2, rpTxA, rpTxParam, rpTxItype, rpMpH, rpMpR;
    std::uint32_t rpMpT, rpAdM, tcBaX, tcBaY, tcBaZ, tcBaN, tcSyX, tcSyY;
    std::uint32_t tcSyZ, tcUsV0, tcUsV1, tcUsRx, tcUsRy, tcUsRz, tcUsRi, tcUsSt;
    std::uint32_t tcScShas2, tcScX, tcScY, tcScZ, rpAtN, rpAtMin, rpAtVal, rpAtMax;
    std::uint32_t rpAtSt, rpLk1, rpLk2, rpLkT, rpLkI, rpLkR, rpLkV, rpItemRegslot, rpItemLevel;
    std::uint32_t rpItemSize, rpItemCount, rpItemAux, rpItemWeak, rpItemId, rpItemTag, rpDescBlock, rpDiIdSlot;
    std::uint32_t rpDiTypeSlot, rpDiByte, rpDiShort, rpDiInt, rpDiFloat, rpDiInt64, rpDiPos, rpDiVec3;
    std::uint32_t rpDiString, rpDiTag, rpBeX, rpBeY, rpBeZ, rpBeType, rpBeData, rpAeType;
    std::uint32_t rpAeData, rpAeHas, rpAeFx, rpAeFy, rpAeFz, rpMeOp, rpMeId, rpMeAmp;
    std::uint32_t rpMePart, rpMeDuration, rpMeTick, rpMeAmbient, rpUaVec, rpUaTick, rpArmHelmet, rpArmChest;
    std::uint32_t rpArmLegs, rpArmBoots, rpPsName, rpPsX, rpPsY, rpPsZ, rpPsVolume, rpPsPitch;
    std::uint32_t rpStAction, rpStText, rpStIn, rpStStay, rpStOut, rpSpDim, rpSpUid, rpSpX;
    std::uint32_t rpSpY, rpSpZ, rpSpName, rpLsSound, rpLsKind, rpSndUndefined, rpSndIdKind, rpSndNameKind, rpLsX, rpLsY, rpLsZ;
    std::uint32_t rpLsData, rpLsEntity, rpLsBaby, rpLsGlobal, rpLsUid, rpLsHas, rpLsFx, rpLsFy;
    std::uint32_t rpLsFz, rpIcWindow, rpIcVec, rpIcCid, rpIcDhas, rpIcDid, rpUgMode, rpArmBody;
    std::uint32_t rpIcStorage, rpMdBitX, rpMdBitY, rpMdBitZ, rpMdBitPitch, rpMdBitYaw, rpMdBitHead, rpTime;
    std::uint32_t rpHealth, rpGamemode, rpApItem, rpApLinks, rpAiMeta, rpAiItem, rpAiPos, rpAiVel;
    std::uint32_t rpAiFish, rpAnAction, rpAnSourceHas, rpAnSource, rpAnHand, rpLkBase, rpUalStride, rpUalMin;
    std::uint32_t rpUalMax, rpUalValue, rpUalDefault, rpUalName, rpPaHead, rpPaFlags, rpAnData, rpIsContainer;
    std::uint32_t rpIsStorage, rpBossType, rpBossHealth, rpBossColour, rpBossOverlay, rpRegVec, rpRegStride, rpRegId;
    std::uint32_t rpRegName, rpApPos, rpApVel, rpApRot, rpApHead, rpApMode, rpApMeta, rpEqItem;
    std::uint32_t rpIcStride, rpIsChas, rpIsShas, rpRegRow0, rpMdGround, rpMdGshift, rpBossName, rpFnameHas;
    std::uint32_t rpFnameValue;
    std::uint32_t scPlN, scPlX, scPlF, scPlP, scPlS, scPsB, scPsS, scPsN, scPsO;
    std::uint32_t scBsM, scBsH, scBsSh, scBmB, scBmE, scBmS, scBmSt, scBmId0, scNpX, scNpY, scNpZ, scNpR, scRqR, scLcB, scLcZ, scLcD, scPaY, scPaP, scPaPitch0, scSgM, scSgD, scSgS, scSgW, scSgSeed0, scApN, scPlA, scCoO, scCoC, scCoL, scCoSt, scCoFalse, scCoK, scCoP, scCoPsh2, scCoType0, scCoLine0, scHsH, scHsP, scHsS, scVwT, scVwS, scVwI, scVwC;
    std::uint32_t moveRuntime, movePosition, moveRotation, moveMode, moveOnGround, playStatus, chunkRadius, disconnectReason, respawnPosition, respawnState, hotbarSlot, hotbarSelect, hotbarWindow, correctPosition, correctDelta, correctTick, correctOnGround, correctType, dimensionId, dimensionPosition, dimensionRespawn, respawnRuntime, disconnectMessage, disconnectKind, mobRuntime, mobSlot, mobHotbar, mobWindow, dimensionHasScreen, dimensionScreen, chunkBlobs, chunkLimit, stackResponses, responseStride, responseId, responseContainers, containerStride, containerSlots, slotStride, slotCount, descImpl, slotWindow, slotIndex, slotDescriptor, chunkHasLimit, chunkBlobShift, slotIndexInSlot, slotNetId, descCount, descHasNetId, descNetIdIndex, descNetId, startPayload, startUnique, startRuntime, startPosition, startPitch, startYaw, networkThreshold, networkAlgorithm, loginVersion, loginRequest, loginRequestSize, subRequest, subRequestSize, transferAddress, transferPort, transferReload, transferExtra, playerSkinPayload, playerSkinSize;
    std::uint32_t possess12ID;
    std::uint32_t possess1DID;
    std::uint32_t possess20ID;
    std::uint32_t possess24ID;
    std::uint32_t possess4BID;
    std::uint32_t possess62ID;
    std::uint32_t possess8AID;
    std::uint32_t possess98ID;
    std::uint32_t possess13EID;
    std::uint32_t possess9BID;
    std::uint32_t possessB6ID;
    std::uint32_t possess23ID;
    std::uint32_t possess16U;
    std::uint32_t possess16R;
    std::uint32_t possess97U;
    std::uint32_t possess97T;
    std::uint32_t possess27B;
    std::uint32_t possess4AB;
    std::uint32_t possess145B;
    std::uint32_t possess146B;
    std::uint32_t possessCB;
    std::uint32_t possessDB;
    std::uint32_t possess21B;
    std::uint32_t possess2CB;
    std::uint32_t possess49B;
    std::uint32_t possess90B;
    std::uint32_t possess3FB;
    std::uint32_t possess4DB;
    std::uint32_t possess4FB;
    std::uint32_t possessCR;
    std::uint32_t possessCA;
    std::uint32_t possessDR;
    std::uint32_t possess21R;
    std::uint32_t possess49U2;
    std::uint32_t possess90T;
    std::uint32_t possess4DO;
    std::uint32_t possessOUUID;
    std::uint32_t possessPLAUUID;
    std::uint32_t possessPLRUUID;
    std::uint32_t possessEH;
    std::uint32_t possessBBH;
    std::uint32_t possess11H1;
    std::uint32_t possess11H2;
    std::uint32_t possess1BH;
    std::uint32_t possess1CH;
    std::uint32_t possess28H;
    std::uint32_t possess9DH;
    std::uint32_t possessFU;
    std::uint32_t possessFR;
    std::uint32_t possess6FH;
    std::uint32_t possessPLEnd;
    std::uint32_t possessPLKind;
    std::uint32_t possessPLStride;
    std::uint32_t possess71V;
    std::uint32_t possess71R;
    std::uint32_t possessZ27;
    std::uint32_t possessZ4A;
    std::uint32_t possessZ145;
    std::uint32_t possessZ146;
    std::uint32_t possessZC;
    std::uint32_t possessZD;
    std::uint32_t possessZ2C;
    std::uint32_t possessZ49;
    std::uint32_t possessZ4F;
    std::uint32_t possessZPL;
    std::uint32_t possessZAbility;
    std::uint32_t addPlayerRuntime, addPlayerAbility, addActorRuntime, interactRuntime, cameraTarget, authInputTick, initializedRuntime, commandRequestUuid, commandOutputUuid, playerListEnd;
};
struct FieldSite { Site site; std::uint8_t at; std::uint8_t width; std::uint32_t Fields::* field; bool inner = false; };
constexpr FieldSite kFieldSites[] = {
    {Site::FieldScPlN, 0x20, 1, &Fields::scPlN, true},
    {Site::FieldScPlX, 0x70, 1, &Fields::scPlX, true},
    {Site::FieldScPlF, 0x3, 1, &Fields::scPlF, true},
    {Site::FieldScPlP, 0x19, 4, &Fields::scPlP, true},
    {Site::FieldScPlS, 0x3, 4, &Fields::scPlS, true},
    {Site::FieldScPsB, 0x3, 1, &Fields::scPsB},
    {Site::FieldScPsS, 0x3, 1, &Fields::scPsS, true},
    {Site::FieldScPsN, 0x14, 1, &Fields::scPsN, true},
    {Site::FieldScPsO, 0x2f, 1, &Fields::scPsO, true},
    {Site::FieldScBsM, 0x3, 1, &Fields::scBsM},
    {Site::FieldScBsH, 0x3, 1, &Fields::scBsH},
    {Site::FieldScBsSh, 0xb, 1, &Fields::scBsSh, true},
    {Site::FieldScBmB, 0x11, 1, &Fields::scBmB},
    {Site::FieldScBmE, 0x15, 1, &Fields::scBmE},
    {Site::FieldScBmS, 0x3, 1, &Fields::scBmS, true},
    {Site::FieldScBmSt, 0x3, 1, &Fields::scBmSt, true},
    {Site::FieldScBmId0, 0x0, 0, &Fields::scBmId0, true},
    {Site::FieldScNpX, 0x16, 1, &Fields::scNpX},
    {Site::FieldScNpY, 0x2a, 1, &Fields::scNpY},
    {Site::FieldScNpZ, 0x2, 1, &Fields::scNpZ},
    {Site::FieldScNpR, 0x8, 1, &Fields::scNpR},
    {Site::FieldScRqR, 0x7, 1, &Fields::scRqR},
    {Site::FieldScLcB, 0x3, 1, &Fields::scLcB},
    {Site::FieldScLcZ, 0x19, 1, &Fields::scLcZ, true},
    {Site::FieldScLcD, 0x19, 1, &Fields::scLcD, true},
    {Site::FieldScPaY, 0x8, 1, &Fields::scPaY, true},
    {Site::FieldScPaY, 0x11, 1, &Fields::scPaP, true},
    {Site::FieldScPaPitch0, 0x0, 0, &Fields::scPaPitch0, true},
    {Site::FieldScSgM, 0x16, 4, &Fields::scSgM},
    {Site::FieldScSgD, 0x1c, 1, &Fields::scSgD, true},
    {Site::FieldScSgS, 0x3, 1, &Fields::scSgS, true},
    {Site::FieldScSgW, 0x3, 1, &Fields::scSgW, true},
    {Site::FieldScSgSeed0, 0x0, 0, &Fields::scSgSeed0, true},
    {Site::FieldScApN, 0x11, 1, &Fields::scApN},
    {Site::FieldScPlA, 0x19, 1, &Fields::scPlA, true},
    {Site::FieldScCoO, 0x19, 1, &Fields::scCoO, true},
    {Site::FieldScCoC, 0x19, 1, &Fields::scCoC, true},
    {Site::FieldScCoL, 0x3, 1, &Fields::scCoL, true},
    {Site::FieldScCoSt, 0x6, 1, &Fields::scCoSt, true},
    {Site::FieldScCoFalse, 0x18, 1, &Fields::scCoFalse, true},
    {Site::FieldScCoK, 0x19, 1, &Fields::scCoK, true},
    {Site::FieldScCoP, 0x19, 1, &Fields::scCoP, true},
    {Site::FieldScCoPsh2, 0xff, 1, &Fields::scCoPsh2, true},
    {Site::FieldScCoType0, 0x0, 0, &Fields::scCoType0, true},
    {Site::FieldScCoLine0, 0x0, 0, &Fields::scCoLine0, true},
    {Site::FieldScHsH, 0x3, 1, &Fields::scHsH},
    {Site::FieldScHsP, 0x16, 1, &Fields::scHsP},
    {Site::FieldScHsS, 0x3, 4, &Fields::scHsS},
    {Site::FieldScVwT, 0x12, 1, &Fields::scVwT},
    {Site::FieldScVwT, 0x2f, 1, &Fields::scVwS},
    {Site::FieldScVwI, 0x8, 1, &Fields::scVwI},
    {Site::FieldScVwI, 0x31, 1, &Fields::scVwC},
    {Site::FieldMoveRuntime, 0x17, 1, &Fields::moveRuntime},
    {Site::FieldMovePosition, 0xd, 1, &Fields::movePosition},
    {Site::FieldMoveRotation, 0xc, 1, &Fields::moveRotation},
    {Site::FieldMoveMode, 0xa, 1, &Fields::moveMode},
    {Site::FieldMoveOnGround, 0xd, 1, &Fields::moveOnGround},
    {Site::FieldPlayStatus, 0xb, 1, &Fields::playStatus},
    {Site::FieldChunkRadius, 0xd, 1, &Fields::chunkRadius},
    {Site::FieldDisconnectReason, 0xa, 1, &Fields::disconnectReason},
    {Site::FieldRespawnPosition, 0x10, 1, &Fields::respawnPosition},
    {Site::FieldRespawnState, 0xd, 1, &Fields::respawnState},
    {Site::FieldHotbarSlot, 0xe, 1, &Fields::hotbarSlot},
    {Site::FieldHotbarSelect, 0xd, 1, &Fields::hotbarSelect},
    {Site::FieldHotbarWindow, 0x11, 1, &Fields::hotbarWindow},
    {Site::FieldCorrectPosition, 0x14, 1, &Fields::correctPosition},
    {Site::FieldCorrectDelta, 0x21, 1, &Fields::correctDelta},
    {Site::FieldCorrectTick, 0xc, 1, &Fields::correctTick},
    {Site::FieldCorrectOnGround, 0x25, 1, &Fields::correctOnGround},
    {Site::FieldCorrectType, 0xd, 1, &Fields::correctType},
    {Site::FieldDimensionId, 0xc, 1, &Fields::dimensionId},
    {Site::FieldDimensionPosition, 0x25, 1, &Fields::dimensionPosition},
    {Site::FieldDimensionTail, 0x1d, 1, &Fields::dimensionRespawn},
    {Site::FieldRespawnRuntime, 0x27, 1, &Fields::respawnRuntime},
    {Site::FieldDisconnectMessage, 0x11, 1, &Fields::disconnectMessage},
    {Site::FieldDisconnectKind, 0xe, 1, &Fields::disconnectKind},
    {Site::FieldMobRuntime, 0x15, 1, &Fields::mobRuntime},
    {Site::FieldMobSlot, 0xd, 4, &Fields::mobSlot},
    {Site::FieldMobHotbar, 0x11, 4, &Fields::mobHotbar},
    {Site::FieldMobHotbar, 0x3, 4, &Fields::mobWindow},
    {Site::FieldDimensionTail, 0x3b, 1, &Fields::dimensionHasScreen},
    {Site::FieldDimensionTail, 0x63, 1, &Fields::dimensionScreen},
    {Site::FieldChunkBlobs, 0x23, 1, &Fields::chunkBlobs},
    {Site::FieldChunkLimit, 0x7, 1, &Fields::chunkLimit},
    {Site::FieldChunkLimit, 0x2, 1, &Fields::chunkHasLimit},
    {Site::FieldChunkBlobs, 0x27, 1, &Fields::chunkBlobShift, true},
    {Site::FieldStackResponses, 0x3, 1, &Fields::stackResponses},
    {Site::FieldStackResponseStride, 0x3, 1, &Fields::responseStride, true},
    {Site::FieldStackResponseId, 0x2, 1, &Fields::responseId, true},
    {Site::FieldStackContainers, 0x3, 1, &Fields::responseContainers, true},
    {Site::FieldStackContainerStride, 0x3, 1, &Fields::containerStride, true},
    {Site::FieldStackSlots, 0x3, 1, &Fields::containerSlots, true},
    {Site::FieldStackSlotStride, 0x3, 1, &Fields::slotStride, true},
    {Site::FieldStackSlotStride, 0x16, 1, &Fields::slotIndexInSlot, true},
    {Site::FieldStackSlotCount, 0x4, 1, &Fields::slotCount, true},
    {Site::FieldStackSlotCount, 0x8, 1, &Fields::slotNetId, true},
    {Site::FieldDescriptor, 0x1b, 1, &Fields::descImpl, true},
    {Site::FieldDescriptor, 0x23, 1, &Fields::descCount, true},
    {Site::FieldDescriptor, 0x30, 1, &Fields::descHasNetId, true},
    {Site::FieldDescriptor, 0x38, 1, &Fields::descNetIdIndex, true},
    {Site::FieldDescriptor, 0x53, 1, &Fields::descNetId, true},
    {Site::FieldSlotWindow, 0x9, 1, &Fields::slotWindow},
    {Site::FieldSlotIndex, 0xc, 1, &Fields::slotIndex},
    {Site::FieldSlotDescriptor, 0x3, 4, &Fields::slotDescriptor},
    {Site::FieldStartPayload, 0x3, 1, &Fields::startPayload},
    {Site::FieldStartUnique, 0x14, 4, &Fields::startUnique, true},
    {Site::FieldStartRuntime, 0x14, 4, &Fields::startRuntime, true},
    {Site::FieldStartPosition, 0x19, 4, &Fields::startPosition, true},
    {Site::FieldStartRotation, 0x25, 4, &Fields::startPitch, true},
    {Site::FieldStartYaw, 0x1b, 4, &Fields::startYaw, true},
    {Site::FieldNetworkThreshold, 0x8, 1, &Fields::networkThreshold},
    {Site::FieldNetworkAlgorithm, 0xc, 1, &Fields::networkAlgorithm},
    {Site::FieldLoginVersion, 0x13, 1, &Fields::loginVersion},
    {Site::FieldLoginRequest, 0xf, 1, &Fields::loginRequest},
    {Site::GameLoginFromStringSite, 0x32, 4, &Fields::loginRequestSize, true},
    {Site::FieldSubLoginRequest, 0x3, 1, &Fields::subRequest},
    {Site::GameSubLoginFromStringSite, 0x32, 4, &Fields::subRequestSize, true},
    {Site::FieldTransferAddress, 0x3, 1, &Fields::transferAddress},
    {Site::FieldTransferPort, 0x2f, 1, &Fields::transferPort},
    {Site::FieldTransferReload, 0x3, 1, &Fields::transferReload},
    {Site::FieldTransferReload, 0x21, 4, &Fields::transferExtra},
    {Site::FieldPlayerSkinPayload, 0x3, 1, &Fields::playerSkinPayload},
    {Site::GamePlayerSkinSizeSite, 0x33, 4, &Fields::playerSkinSize, true},
    {Site::FieldPossess12ID, 0x3, 1, &Fields::possess12ID},
    {Site::FieldPossess1DID, 0x3, 1, &Fields::possess1DID},
    {Site::FieldPossess20ID, 0x3, 1, &Fields::possess20ID},
    {Site::FieldPossess24ID, 0x3, 1, &Fields::possess24ID},
    {Site::FieldPossess4BID, 0x8, 1, &Fields::possess4BID},
    {Site::FieldPossess62ID, 0x13, 1, &Fields::possess62ID},
    {Site::FieldPossess8AID, 0x19, 1, &Fields::possess8AID},
    {Site::FieldPossess98ID, 0x3, 1, &Fields::possess98ID},
    {Site::FieldPossess13EID, 0x3, 1, &Fields::possess13EID},
    {Site::FieldPossess9BID, 0xd, 1, &Fields::possess9BID},
    {Site::FieldPossessB6ID, 0xd, 4, &Fields::possessB6ID},
    {Site::FieldPossess23ID, 0x8, 1, &Fields::possess23ID},
    {Site::FieldPossess16U, 0x13, 1, &Fields::possess16U},
    {Site::FieldPossess16R, 0x26, 1, &Fields::possess16R},
    {Site::FieldPossess97U, 0x29, 1, &Fields::possess97U},
    {Site::FieldPossess97T, 0x21, 1, &Fields::possess97T},
    {Site::FieldPossess27B, 0x3, 1, &Fields::possess27B},
    {Site::FieldPossess4AB, 0x3, 1, &Fields::possess4AB},
    {Site::FieldPossess145B, 0x3, 1, &Fields::possess145B},
    {Site::FieldPossess146B, 0x3, 1, &Fields::possess146B},
    {Site::FieldPossessCB, 0x3, 1, &Fields::possessCB},
    {Site::FieldPossessDB, 0x3, 1, &Fields::possessDB},
    {Site::FieldPossess21B, 0x3, 1, &Fields::possess21B},
    {Site::FieldPossess2CB, 0x3, 1, &Fields::possess2CB},
    {Site::FieldPossess49B, 0x3, 1, &Fields::possess49B},
    {Site::FieldPossess90B, 0x3, 1, &Fields::possess90B},
    {Site::FieldPossess3FB, 0x3, 1, &Fields::possess3FB},
    {Site::FieldPossess4DB, 0x3, 1, &Fields::possess4DB},
    {Site::FieldPossess4FB, 0x3, 1, &Fields::possess4FB},
    {Site::FieldPossessCR, 0x19, 1, &Fields::possessCR, true},
    {Site::FieldPossessCA, 0x3, 4, &Fields::possessCA, true},
    {Site::FieldPossessDR, 0x19, 1, &Fields::possessDR, true},
    {Site::FieldPossess21R, 0x19, 1, &Fields::possess21R, true},
    {Site::FieldPossess49U2, 0x19, 1, &Fields::possess49U2, true},
    {Site::FieldPossess90T, 0x19, 1, &Fields::possess90T, true},
    {Site::FieldPossess4DO, 0x3, 1, &Fields::possess4DO, true},
    {Site::FieldPossessOUUID, 0x19, 1, &Fields::possessOUUID, true},
    {Site::FieldPossessPLAUUID, 0x19, 1, &Fields::possessPLAUUID, true},
    {Site::FieldPossessPLRUUID, 0x19, 1, &Fields::possessPLRUUID, true},
    {Site::FieldPossessEH, 0x3, 1, &Fields::possessEH},
    {Site::FieldPossessBBH, 0xb, 1, &Fields::possessBBH},
    {Site::FieldPossess11H1, 0x15, 1, &Fields::possess11H1},
    {Site::FieldPossess11H2, 0x3, 1, &Fields::possess11H2},
    {Site::FieldPossess1BH, 0x3, 1, &Fields::possess1BH},
    {Site::FieldPossess1CH, 0x3, 1, &Fields::possess1CH},
    {Site::FieldPossess28H, 0xa, 1, &Fields::possess28H},
    {Site::FieldPossess9DH, 0x3, 1, &Fields::possess9DH},
    {Site::FieldPossessFU, 0x3, 1, &Fields::possessFU},
    {Site::FieldPossessFR, 0xa, 1, &Fields::possessFR},
    {Site::FieldPossess6FH, 0x23, 1, &Fields::possess6FH},
    {Site::FieldPossessPLEnd, 0x3, 1, &Fields::possessPLEnd, true},
    {Site::FieldPossessPLKind, 0x2, 4, &Fields::possessPLKind, true},
    {Site::FieldPossessPLStride, 0x16, 4, &Fields::possessPLStride, true},
    {Site::FieldPossess71V, 0x3, 4, &Fields::possess71V, true},
    {Site::FieldPossess71R, 0x3, 4, &Fields::possess71R, true},
    {Site::FieldPossessZ27, 0x0, 0, &Fields::possessZ27, true},
    {Site::FieldPossessZ4A, 0x0, 0, &Fields::possessZ4A, true},
    {Site::FieldPossessZ145, 0x0, 0, &Fields::possessZ145, true},
    {Site::FieldPossessZ146, 0x0, 0, &Fields::possessZ146, true},
    {Site::FieldPossessZC, 0x0, 0, &Fields::possessZC, true},
    {Site::FieldPossessZD, 0x0, 0, &Fields::possessZD, true},
    {Site::FieldPossessZ2C, 0x0, 0, &Fields::possessZ2C, true},
    {Site::FieldPossessZ49, 0x0, 0, &Fields::possessZ49, true},
    {Site::FieldPossessZ4F, 0x0, 0, &Fields::possessZ4F, true},
    {Site::FieldPossessZPL, 0x0, 0, &Fields::possessZPL, true},
    {Site::FieldPossessZAbility, 0x0, 0, &Fields::possessZAbility, true},
    {Site::FieldTcLcN, 0x19, 1, &Fields::tcLcN, true},
    {Site::FieldTcLcS, 0x19, 1, &Fields::tcLcS, true},
    {Site::FieldTcScB, 0x3, 1, &Fields::tcScB, false},
    {Site::FieldTcScD, 0x19, 1, &Fields::tcScD, true},
    {Site::FieldTcScV, 0x3, 1, &Fields::tcScV, true},
    {Site::FieldTcScSt, 0xa, 4, &Fields::tcScSt, true},
    {Site::FieldTcScDy, 0x9, 1, &Fields::tcScDy, true},
    {Site::FieldTcScDz, 0x4, 1, &Fields::tcScDz, true},
    {Site::FieldTcScR, 0x4, 1, &Fields::tcScR, true},
    {Site::FieldRpMaF, 0x21, 1, &Fields::rpMaF, false},
    {Site::FieldRpMaP, 0x26, 1, &Fields::rpMaP, false},
    {Site::FieldRpMaY, 0x48, 1, &Fields::rpMaY, false},
    {Site::FieldRpMaZ, 0xa, 1, &Fields::rpMaZ, false},
    {Site::FieldRpMaRx, 0xc, 1, &Fields::rpMaRx, false},
    {Site::FieldRpMaRy, 0x2e, 1, &Fields::rpMaRy, false},
    {Site::FieldRpMaRh, 0x47, 1, &Fields::rpMaRh, false},
    {Site::FieldRpLeT, 0x7, 1, &Fields::rpLeT, false},
    {Site::FieldRpLeX, 0x26, 1, &Fields::rpLeX, false},
    {Site::FieldRpLeY, 0x48, 1, &Fields::rpLeY, false},
    {Site::FieldRpLeZ, 0x6a, 1, &Fields::rpLeZ, false},
    {Site::FieldRpLeD, 0x6e, 1, &Fields::rpLeD, false},
    {Site::FieldTcUbX, 0x2, 1, &Fields::tcUbX, false},
    {Site::FieldTcUbY, 0x2, 1, &Fields::tcUbY, false},
    {Site::FieldTcUbZ, 0x2, 1, &Fields::tcUbZ, false},
    {Site::FieldTcUbR, 0x2, 1, &Fields::tcUbR, false},
    {Site::FieldTcUbL, 0x2c, 1, &Fields::tcUbL, false},
    {Site::FieldRpAaT, 0x19, 1, &Fields::rpAaT, true},
    {Site::FieldRpAaA, 0x3, 1, &Fields::rpAaA, true},
    {Site::FieldRpAaM, 0x3, 1, &Fields::rpAaM, true},
    {Site::FieldRpAaL, 0x19, 4, &Fields::rpAaL, true},
    {Site::FieldRpAdT, 0x19, 1, &Fields::rpAdT, true},
    {Site::FieldTcLcC2, 0x3, 1, &Fields::tcLcC2, false},
    {Site::FieldTcLcU2, 0x6, 4, &Fields::tcLcU2, false},
    {Site::FieldTcScC, 0x13, 1, &Fields::tcScC, false},
    {Site::FieldTcScS, 0x19, 1, &Fields::tcScS, true},
    {Site::FieldTcScId, 0x19, 4, &Fields::tcScId, true},
    {Site::FieldTcScIh, 0x14, 4, &Fields::tcScIh, true},
    {Site::FieldRpAaP2, 0x3, 1, &Fields::rpAaP2, false},
    {Site::FieldRpAaV2, 0x6, 1, &Fields::rpAaV2, false},
    {Site::FieldRpAaRot2, 0x6, 1, &Fields::rpAaRot2, false},
    {Site::FieldRpAaH2, 0x4, 4, &Fields::rpAaH2, false},
    {Site::FieldRpAaBy2, 0xa, 4, &Fields::rpAaBy2, false},
    {Site::FieldRpMdF0, 0x14, 1, &Fields::rpMdF0, false},
    {Site::FieldRpMdF1, 0x8, 1, &Fields::rpMdF1, false},
    {Site::FieldRpMdX, 0x9, 1, &Fields::rpMdX, true},
    {Site::FieldRpMdY, 0x5, 1, &Fields::rpMdY, true},
    {Site::FieldRpMdZ, 0x9, 1, &Fields::rpMdZ, true},
    {Site::FieldRpMdP, 0xa, 1, &Fields::rpMdP, true},
    {Site::FieldRpMdR, 0x8, 1, &Fields::rpMdR, true},
    {Site::FieldRpMdH, 0x3, 1, &Fields::rpMdH, true},
    {Site::FieldRpMdT, 0xb, 1, &Fields::rpMdT, false},
    {Site::FieldRpTxL, 0x18, 1, &Fields::rpTxL, false},
    {Site::FieldRpTxK, 0x3, 4, &Fields::rpTxK, false},
    {Site::FieldRpTxV, 0x3, 1, &Fields::rpTxV, true},
    {Site::FieldTcScDx, 0x0, 0, &Fields::tcScDx, true},
    {Site::FieldRpTxB, 0x3, 1, &Fields::rpTxB, false},
    {Site::FieldRpTxM0, 0x19, 1, &Fields::rpTxM0, true},
    {Site::FieldRpTxM1, 0xd, 1, &Fields::rpTxM1, true},
    {Site::FieldRpTxM2, 0x19, 1, &Fields::rpTxM2, true},
    {Site::FieldRpTxA, 0xd, 1, &Fields::rpTxA, true},
    {Site::FieldRpTxParam, 0x19, 1, &Fields::rpTxParam, true},
    {Site::FieldRpTxItype, 0x0, 0, &Fields::rpTxItype, true},
    {Site::FieldRpMpH, 0x19, 1, &Fields::rpMpH, true},
    {Site::FieldRpMpR, 0x12, 1, &Fields::rpMpR, false},
    {Site::FieldRpMpT, 0x19, 1, &Fields::rpMpT, true},
    {Site::FieldRpAdM, 0x3, 1, &Fields::rpAdM, false},
    {Site::FieldTcBaX, 0x2, 1, &Fields::tcBaX, false},
    {Site::FieldTcBaY, 0x2, 1, &Fields::tcBaY, false},
    {Site::FieldTcBaZ, 0x8, 1, &Fields::tcBaZ, false},
    {Site::FieldTcBaN, 0x3d, 1, &Fields::tcBaN, false},
    {Site::FieldTcSyX, 0x2, 1, &Fields::tcSyX, false},
    {Site::FieldTcSyY, 0x2, 1, &Fields::tcSyY, false},
    {Site::FieldTcSyZ, 0x1f, 1, &Fields::tcSyZ, false},
    {Site::FieldTcUsV0, 0x3, 1, &Fields::tcUsV0, false},
    {Site::FieldTcUsV1, 0xb, 1, &Fields::tcUsV1, false},
    {Site::FieldTcUsRx, 0x0, 0, &Fields::tcUsRx, true},
    {Site::FieldTcUsRy, 0x1f, 1, &Fields::tcUsRy, true},
    {Site::FieldTcUsRz, 0x3c, 1, &Fields::tcUsRz, true},
    {Site::FieldTcUsRi, 0x19, 1, &Fields::tcUsRi, true},
    {Site::FieldTcUsSt, 0x12, 1, &Fields::tcUsSt, true},
    {Site::FieldTcScShas2, 0x36, 1, &Fields::tcScShas2, true},
    {Site::FieldTcScX, 0xe, 1, &Fields::tcScX, false},
    {Site::FieldTcScY, 0xb, 1, &Fields::tcScY, false},
    {Site::FieldTcScZ, 0x7, 1, &Fields::tcScZ, false},
    {Site::FieldRpAtN, 0x0, 0, &Fields::rpAtN, true},
    {Site::FieldRpAtMin, 0x8, 1, &Fields::rpAtMin, true},
    {Site::FieldRpAtVal, 0x5, 1, &Fields::rpAtVal, true},
    {Site::FieldRpAtMax, 0xb, 1, &Fields::rpAtMax, true},
    {Site::FieldRpAtSt, 0x3, 1, &Fields::rpAtSt, true},
    {Site::FieldRpLk1, 0x8, 1, &Fields::rpLk1, false},
    {Site::FieldRpLk2, 0x3, 1, &Fields::rpLk2, false},
    {Site::FieldRpLkT, 0x1d, 1, &Fields::rpLkT, false},
    {Site::FieldRpLkI, 0x2d, 1, &Fields::rpLkI, false},
    {Site::FieldRpLkR, 0x21, 1, &Fields::rpLkR, false},
    {Site::FieldRpLkV, 0xd, 1, &Fields::rpLkV, false},
    {Site::FieldRpItemRegslot, 0x23, 4, &Fields::rpItemRegslot, true},
    {Site::FieldRpItemRegslot, 0x3, 4, &Fields::rpItemLevel},
    {Site::FieldRpItemSize, 0x17, 4, &Fields::rpItemSize, true},
    {Site::FieldRpItemCount, 0x11, 1, &Fields::rpItemCount, true},
    {Site::FieldRpItemAux, 0x14, 1, &Fields::rpItemAux, true},
    {Site::FieldRpItemWeak, 0x3, 1, &Fields::rpItemWeak, true},
    {Site::FieldRpItemId, 0x3, 4, &Fields::rpItemId, true},
    {Site::FieldRpItemTag, 0xb, 1, &Fields::rpItemTag, true},
    {Site::FieldRpDescBlock, 0x2, 1, &Fields::rpDescBlock, true},
    {Site::FieldRpDiIdSlot, 0x6, 1, &Fields::rpDiIdSlot, true},
    {Site::FieldRpDiTypeSlot, 0xf, 1, &Fields::rpDiTypeSlot, true},
    {Site::FieldRpDiByte, 0x14, 1, &Fields::rpDiByte, true},
    {Site::FieldRpDiShort, 0x14, 1, &Fields::rpDiShort, true},
    {Site::FieldRpDiInt, 0x13, 1, &Fields::rpDiInt, true},
    {Site::FieldRpDiFloat, 0x9, 1, &Fields::rpDiFloat, true},
    {Site::FieldRpDiInt64, 0x14, 1, &Fields::rpDiInt64, true},
    {Site::FieldRpDiPos, 0x3, 1, &Fields::rpDiPos, true},
    {Site::FieldRpDiVec3, 0x7, 1, &Fields::rpDiVec3, true},
    {Site::FieldRpDiString, 0xa, 1, &Fields::rpDiString, true},
    {Site::FieldRpDiTag, 0x3, 1, &Fields::rpDiTag, true},
    {Site::FieldRpBeX, 0x2, 1, &Fields::rpBeX, false},
    {Site::FieldRpBeY, 0x2, 1, &Fields::rpBeY, false},
    {Site::FieldRpBeZ, 0x1f, 1, &Fields::rpBeZ, false},
    {Site::FieldRpBeType, 0x3c, 1, &Fields::rpBeType, false},
    {Site::FieldRpBeData, 0x59, 1, &Fields::rpBeData, false},
    {Site::FieldRpAeType, 0x3, 1, &Fields::rpAeType, false},
    {Site::FieldRpAeData, 0x19, 1, &Fields::rpAeData, false},
    {Site::FieldRpAeHas, 0x37, 1, &Fields::rpAeHas, false},
    {Site::FieldRpAeFx, 0x11, 1, &Fields::rpAeFx, false},
    {Site::FieldRpAeFy, 0x33, 1, &Fields::rpAeFy, false},
    {Site::FieldRpAeFz, 0x55, 1, &Fields::rpAeFz, false},
    {Site::FieldRpMeOp, 0x21, 1, &Fields::rpMeOp, false},
    {Site::FieldRpMeId, 0x3e, 1, &Fields::rpMeId, false},
    {Site::FieldRpMeAmp, 0x3d, 1, &Fields::rpMeAmp, false},
    {Site::FieldRpMePart, 0x5b, 1, &Fields::rpMePart, false},
    {Site::FieldRpMeDuration, 0x2, 1, &Fields::rpMeDuration, false},
    {Site::FieldRpMeTick, 0x9, 1, &Fields::rpMeTick, false},
    {Site::FieldRpMeAmbient, 0x2b, 1, &Fields::rpMeAmbient, false},
    {Site::FieldRpUaVec, 0x2d, 1, &Fields::rpUaVec, false},
    {Site::FieldRpUaTick, 0x10, 1, &Fields::rpUaTick, false},
    {Site::FieldRpArmHelmet, 0x3, 1, &Fields::rpArmHelmet, false},
    {Site::FieldRpArmChest, 0xf, 4, &Fields::rpArmChest, false},
    {Site::FieldRpArmLegs, 0x1e, 4, &Fields::rpArmLegs, false},
    {Site::FieldRpArmBoots, 0x3, 4, &Fields::rpArmBoots, false},
    {Site::FieldRpPsName, 0x3, 1, &Fields::rpPsName, false},
    {Site::FieldRpPsX, 0x2, 1, &Fields::rpPsX, false},
    {Site::FieldRpPsY, 0x1f, 1, &Fields::rpPsY, false},
    {Site::FieldRpPsZ, 0x3c, 1, &Fields::rpPsZ, false},
    {Site::FieldRpPsVolume, 0x21, 1, &Fields::rpPsVolume, false},
    {Site::FieldRpPsPitch, 0x43, 1, &Fields::rpPsPitch, false},
    {Site::FieldRpStAction, 0x12, 1, &Fields::rpStAction, false},
    {Site::FieldRpStText, 0x36, 1, &Fields::rpStText, false},
    {Site::FieldRpStIn, 0x2, 1, &Fields::rpStIn, false},
    {Site::FieldRpStStay, 0x2, 1, &Fields::rpStStay, false},
    {Site::FieldRpStOut, 0x1f, 4, &Fields::rpStOut, false},
    {Site::FieldRpSpDim, 0x13, 1, &Fields::rpSpDim, false},
    {Site::FieldRpSpUid, 0x31, 1, &Fields::rpSpUid, false},
    {Site::FieldRpSpX, 0x40, 1, &Fields::rpSpX, false},
    {Site::FieldRpSpY, 0x4, 1, &Fields::rpSpY, false},
    {Site::FieldRpSpZ, 0x4, 1, &Fields::rpSpZ, false},
    {Site::FieldRpSpName, 0x2e, 1, &Fields::rpSpName, false},
    {Site::FieldRpLsSound, 0x3, 1, &Fields::rpLsSound, false},
    {Site::FieldRpLsKind, 0x7, 1, &Fields::rpLsKind, false},
    {Site::FieldRpSndUndefined, 0x5, 4, &Fields::rpSndUndefined, true},
    {Site::FieldRpSndIdKind, 0xa, 1, &Fields::rpSndIdKind, true},
    {Site::FieldRpSndNameKind, 0x2, 1, &Fields::rpSndNameKind, true},
    {Site::FieldRpLsX, 0x12, 4, &Fields::rpLsX, false},
    {Site::FieldRpLsY, 0x34, 4, &Fields::rpLsY, false},
    {Site::FieldRpLsZ, 0x4, 4, &Fields::rpLsZ, false},
    {Site::FieldRpLsData, 0x1c, 4, &Fields::rpLsData, false},
    {Site::FieldRpLsEntity, 0x3b, 1, &Fields::rpLsEntity, false},
    {Site::FieldRpLsBaby, 0x2f, 4, &Fields::rpLsBaby, false},
    {Site::FieldRpLsGlobal, 0x3, 4, &Fields::rpLsGlobal, false},
    {Site::FieldRpLsUid, 0x24, 1, &Fields::rpLsUid, false},
    {Site::FieldRpLsHas, 0x27, 4, &Fields::rpLsHas, false},
    {Site::FieldRpLsFx, 0x11, 4, &Fields::rpLsFx, false},
    {Site::FieldRpLsFy, 0x2b, 4, &Fields::rpLsFy, false},
    {Site::FieldRpLsFz, 0x50, 4, &Fields::rpLsFz, false},
    {Site::FieldRpIcWindow, 0x10, 1, &Fields::rpIcWindow, false},
    {Site::FieldRpIcVec, 0x29, 4, &Fields::rpIcVec, false},
    {Site::FieldRpIcCid, 0xd, 1, &Fields::rpIcCid, false},
    {Site::FieldRpIcDhas, 0x2b, 1, &Fields::rpIcDhas, false},
    {Site::FieldRpIcDid, 0x4, 1, &Fields::rpIcDid, false},
    {Site::FieldRpUgMode, 0xb, 1, &Fields::rpUgMode, false},
    {Site::FieldRpArmBody, 0x8, 4, &Fields::rpArmBody, false},
    {Site::FieldRpIcStorage, 0x3, 1, &Fields::rpIcStorage, false},
    {Site::FieldRpMdBitX, 0xe, 1, &Fields::rpMdBitX, true},
    {Site::FieldRpMdBitY, 0x12, 1, &Fields::rpMdBitY, true},
    {Site::FieldRpMdBitZ, 0xe, 1, &Fields::rpMdBitZ, true},
    {Site::FieldRpMdBitPitch, 0x12, 1, &Fields::rpMdBitPitch, true},
    {Site::FieldRpMdBitYaw, 0xc, 1, &Fields::rpMdBitYaw, true},
    {Site::FieldRpMdBitHead, 0x2, 1, &Fields::rpMdBitHead, true},
    {Site::FieldRpTime, 0x6, 1, &Fields::rpTime, false},
    {Site::FieldRpHealth, 0x2, 1, &Fields::rpHealth, false},
    {Site::FieldRpGamemode, 0x4, 1, &Fields::rpGamemode, false},
    {Site::FieldRpApItem, 0x11, 4, &Fields::rpApItem, false},
    {Site::FieldRpApLinks, 0x15, 4, &Fields::rpApLinks, false},
    {Site::FieldRpAiMeta, 0x3, 1, &Fields::rpAiMeta, false},
    {Site::FieldRpAiItem, 0xa, 1, &Fields::rpAiItem, false},
    {Site::FieldRpAiPos, 0x6, 4, &Fields::rpAiPos, false},
    {Site::FieldRpAiVel, 0x3, 4, &Fields::rpAiVel, false},
    {Site::FieldRpAiFish, 0xe, 4, &Fields::rpAiFish, false},
    {Site::FieldRpAnAction, 0x9, 1, &Fields::rpAnAction, false},
    {Site::FieldRpAnSourceHas, 0x6, 1, &Fields::rpAnSourceHas, false},
    {Site::FieldRpAnSource, 0x4, 1, &Fields::rpAnSource, false},
    {Site::FieldRpAnHand, 0xd, 1, &Fields::rpAnHand, false},
    {Site::FieldRpLkBase, 0x3, 1, &Fields::rpLkBase, false},
    {Site::FieldRpUalStride, 0x4, 1, &Fields::rpUalStride, true},
    {Site::FieldRpUalMin, 0xa, 1, &Fields::rpUalMin, true},
    {Site::FieldRpUalMax, 0x4, 1, &Fields::rpUalMax, true},
    {Site::FieldRpUalValue, 0x0, 0, &Fields::rpUalValue, true},
    {Site::FieldRpUalDefault, 0x4, 1, &Fields::rpUalDefault, true},
    {Site::FieldRpUalName, 0x2e, 1, &Fields::rpUalName, true},
    {Site::FieldRpPaHead, 0x19, 1, &Fields::rpPaHead, true},
    {Site::FieldRpPaFlags, 0x3, 1, &Fields::rpPaFlags, true},
    {Site::FieldRpAnData, 0x19, 1, &Fields::rpAnData, true},
    {Site::FieldRpIsContainer, 0x3, 1, &Fields::rpIsContainer, true},
    {Site::FieldRpIsStorage, 0x3, 1, &Fields::rpIsStorage, true},
    {Site::FieldRpBossType, 0x3, 1, &Fields::rpBossType, true},
    {Site::FieldRpBossHealth, 0x19, 1, &Fields::rpBossHealth, true},
    {Site::FieldRpBossColour, 0x3, 1, &Fields::rpBossColour, true},
    {Site::FieldRpBossOverlay, 0x3, 1, &Fields::rpBossOverlay, true},
    {Site::FieldRpRegVec, 0x74, 1, &Fields::rpRegVec, false},
    {Site::FieldRpRegStride, 0xd, 1, &Fields::rpRegStride, true},
    {Site::FieldRpRegId, 0x19, 1, &Fields::rpRegId, true},
    {Site::FieldRpRegName, 0xde, 1, &Fields::rpRegName, true},
    {Site::FieldRpApPos, 0x11, 4, &Fields::rpApPos, false},
    {Site::FieldRpApVel, 0x14, 4, &Fields::rpApVel, false},
    {Site::FieldRpApRot, 0x19, 1, &Fields::rpApRot, true},
    {Site::FieldRpApHead, 0x19, 1, &Fields::rpApHead, true},
    {Site::FieldRpApMode, 0x19, 4, &Fields::rpApMode, true},
    {Site::FieldRpApMeta, 0x3, 4, &Fields::rpApMeta, true},
    {Site::FieldRpEqItem, 0x19, 1, &Fields::rpEqItem, true},
    {Site::FieldRpIcStride, 0x22, 1, &Fields::rpIcStride, true},
    {Site::FieldRpIsChas, 0x13, 1, &Fields::rpIsChas, false},
    {Site::FieldRpIsShas, 0x1b, 1, &Fields::rpIsShas, true},
    {Site::FieldRpRegRow0, 0x0, 0, &Fields::rpRegRow0, true},
    {Site::FieldRpMdGround, 0xd, 1, &Fields::rpMdGround, true},
    {Site::FieldRpMdGshift, 0x6, 1, &Fields::rpMdGshift, true},
    {Site::FieldRpBossName, 0x13, 1, &Fields::rpBossName, false},
    {Site::FieldRpFnameHas, 0xb, 1, &Fields::rpFnameHas, true},
    {Site::FieldRpFnameValue, 0x8, 1, &Fields::rpFnameValue, true},
    {Site::FieldRpLkStride, 0x14, 1, &Fields::rpLkStride, true},
};
constexpr std::uint32_t kMissing = 0xffffffffu;
inline bool plausibleField(std::uint32_t v, bool inner) { return inner ? v < 0x1000 : v >= 0x30 && v < 0x2000; }
inline std::uint32_t fieldSum(std::uint32_t a, std::uint32_t b)
{
    if (a == kMissing || b == kMissing) return kMissing;
    const auto value = a + b;
    return value >= a && plausibleField(value, false) ? value : kMissing;
}
template<class... T> inline bool have(T... values) { return ((values != kMissing) && ...); }
template<class T> std::optional<T> get(const std::byte* at)
{
    T value{};
    if (!memory::copyGuarded(at, &value, sizeof value)) return std::nullopt;
    return value;
}
inline std::optional<protocol::Vec3> getVec(const std::byte* at)
{
    const auto x = get<float>(at), y = get<float>(at + 4), z = get<float>(at + 8);
    if (!x || !y || !z) return std::nullopt;
    return protocol::Vec3{*x, *y, *z};
}
inline void* functionStart(std::byte* site)
{
    if (!site) return nullptr;
    DWORD64 imageBase = 0;
    const auto* entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(site), &imageBase, nullptr);
    return entry ? reinterpret_cast<void*>(imageBase + entry->BeginAddress) : nullptr;
}
const Fields& fields();
}
