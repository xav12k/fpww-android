/*
 * uplay_r1.c - Clean-room offline Ubisoft Connect (Uplay R1, Win64) compatibility layer
 * for Watch_Dogs (uplay_r1_loader64.dll).
 *
 * Implements offline ownership/session queries and real local file-backed UPLAY_SAVE_*
 * persistence in W64_SAVEDIR (Android/media/com.fpww.volvisionmods/saves/).
 */
#define _GNU_SOURCE
#include "w64.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_up_savedir[1200];

static const char *up_savedir(void)
{
    if (!g_up_savedir[0]) {
        const char *env = getenv("W64_SAVEDIR");
        if (env && *env) snprintf(g_up_savedir, sizeof g_up_savedir, "%s", env);
        else snprintf(g_up_savedir, sizeof g_up_savedir, "%s/saves", w64_userdir[0] ? w64_userdir : ".");
        mkdir(g_up_savedir, 0777);
    }
    return g_up_savedir;
}

static void up_save_path(uint32_t slot, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%u.save", up_savedir(), slot);
}

static void up_name_path(uint32_t slot, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%u.name", up_savedir(), slot);
}

/* Overlapped struct: we mark completed immediately (status = 0 = OK). */
static void up_complete_ov(uint64_t ov, uint32_t res)
{
    if (ov > 0x10000) {
        wr32(ov + 0, 1);    /* completed */
        wr32(ov + 4, res);  /* UPLAY_OverlappedResult: 0 = OK */
    }
}

/* ---- lifecycle ---- */
static void UPLAY_Startup_(CPU *c)
{
    w64_log("[uplay] UPLAY_Startup(id=%u, ver=%u, lang=%s) -> 0 (offline)",
            AU(0), AU(1), A(2) ? (const char *)AP(2) : "");
    RET(0); /* 0 = UPLAY_StartResult_Ok */
}
static void UPLAY_Quit_(CPU *c) { RET(1); }
static void UPLAY_Update_(CPU *c) { RET(1); }
static void UPLAY_Release_(CPU *c) { if (A(0)) free(AP(0)); RET(1); }
static void UPLAY_GetLastError_(CPU *c) { if (A(0)) wr32(A(0), 0); RET(0); }
static void UPLAY_GetNextEvent_(CPU *c) { RET(0); }
static void UPLAY_PeekNextEvent_(CPU *c) { RET(0); }
static void UPLAY_HasOverlappedOperationCompleted_(CPU *c) { RET(1); }
static void UPLAY_GetOverlappedOperationResult_(CPU *c)
{
    uint64_t ov = A(0), out = A(1);
    uint32_t res = (ov > 0x10000) ? rd32(ov + 4) : 0;
    if (out) wr32(out, res);
    RET(1);
}

/* ---- user / ownership ---- */
static void UPLAY_USER_IsOwned_(CPU *c) { RET(1); }
static void UPLAY_USER_IsInOfflineMode_(CPU *c) { RET(1); }
static void UPLAY_USER_IsConnected_(CPU *c) { RET(0); }
static void UPLAY_USER_GetUsernameUtf8_(CPU *c) { static const char s[] = "Aiden"; RET((uint64_t)(uintptr_t)s); }
static void UPLAY_USER_GetAccountIdUtf8_(CPU *c) { static const char s[] = "00000000-0000-0000-0000-000000000001"; RET((uint64_t)(uintptr_t)s); }
static void UPLAY_USER_GetEmailUtf8_(CPU *c) { static const char s[] = "offline@local"; RET((uint64_t)(uintptr_t)s); }
static void UPLAY_USER_GetTicketUtf8_(CPU *c) { static const char s[] = ""; RET((uint64_t)(uintptr_t)s); }
static void UPLAY_USER_GetCdKeyUtf8_(CPU *c) { static const char s[] = "OFFLINE-LOCAL-COPY"; RET((uint64_t)(uintptr_t)s); }
static void UPLAY_USER_GetCdKeys_(CPU *c)
{
    if (A(0)) {
        uint64_t *list = calloc(2, sizeof(uint64_t));
        wr64(A(0), (uint64_t)(uintptr_t)list);
    }
    up_complete_ov(A(1), 0);
    RET(1);
}
static void UPLAY_USER_SetGameSession_(CPU *c) { RET(1); }
static void UPLAY_USER_ClearGameSession_(CPU *c) { RET(1); }

/* ---- installer chunks ---- */
static void UPLAY_INSTALLER_Init_(CPU *c) { RET(1); }
static void UPLAY_INSTALLER_AreChunksInstalled_(CPU *c) { RET(1); }
static void UPLAY_INSTALLER_GetLanguageUtf8_(CPU *c) { static const char s[] = "en-US"; RET((uint64_t)(uintptr_t)s); }
static void UPLAY_INSTALLER_UpdateInstallOrder_(CPU *c) { RET(1); }
static void UPLAY_INSTALLER_GetChunkIdsFromTag_(CPU *c)
{
    if (A(1)) {
        uint64_t *list = calloc(2, sizeof(uint64_t));
        wr64(A(1), (uint64_t)(uintptr_t)list);
    }
    RET(1);
}
static void UPLAY_INSTALLER_ReleaseChunkIdList_(CPU *c) { if (A(0)) free(AP(0)); RET(1); }

/* ---- local file-backed UPLAY_SAVE_* ---- */
#define UP_MAX_HANDLES 32
typedef struct {
    int used;
    int fd;
    uint32_t slot;
} up_save_t;
static up_save_t g_saves[UP_MAX_HANDLES];

/* UPLAY_SAVE_Open(uint32_t aSlotId, uint32_t aMode, UPLAY_SAVE_Handle* aOutSaveHandle, UPLAY_Overlapped* aOverlapped)
 * aMode: 0 = Read, 1 = Write; UPLAY_SAVE_Handle is unsigned int (32-bit) on Win64. */
static void UPLAY_SAVE_Open_(CPU *c)
{
    uint32_t slot = AU(0), mode = AU(1);
    uint64_t out_h = A(2), ov = A(3);
    char p[1400];
    up_save_path(slot, p, sizeof p);
    int fd = (mode == 1)
           ? open(p, O_RDWR | O_CREAT | O_TRUNC, 0666)
           : open(p, O_RDONLY);
    if (fd < 0) {
        if (out_h) wr32(out_h, 0);
        up_complete_ov(ov, 1); /* error / not found */
        RET(0);
    }
    int idx = -1;
    for (int i = 0; i < UP_MAX_HANDLES; i++) if (!g_saves[i].used) { idx = i; break; }
    if (idx < 0) { close(fd); up_complete_ov(ov, 1); RET(0); }
    g_saves[idx].used = 1;
    g_saves[idx].fd = fd;
    g_saves[idx].slot = slot;
    if (out_h) wr32(out_h, (uint32_t)(idx + 1));
    up_complete_ov(ov, 0);
    w64_log("[uplay] SAVE_Open(slot=%u, mode=%u) -> h=%d (%s)", slot, mode, idx + 1, p);
    RET(1);
}

static void UPLAY_SAVE_Close_(CPU *c)
{
    uint32_t h = AU(0);
    if (h >= 1 && h <= UP_MAX_HANDLES && g_saves[h - 1].used) {
        close(g_saves[h - 1].fd);
        g_saves[h - 1].used = 0;
    }
    RET(1);
}

/* UPLAY_SAVE_Read(Handle, NumBytes, Offset, void** OutBufferPtr, uint32_t* OutNumRead, Overlapped)
 * NOTE: Uplay R1 passes a pointer-to-pointer (void**) for the data buffer in both Read and Write! */
static void UPLAY_SAVE_Read_(CPU *c)
{
    uint32_t h = AU(0), nb = AU(1), off = AU(2);
    uint64_t buf_pp = A(3), out_n = A(4), ov = A(5);
    uint64_t dst_addr = buf_pp ? rd64(buf_pp) : 0;
    if (h < 1 || h > UP_MAX_HANDLES || !g_saves[h - 1].used || !dst_addr) {
        if (out_n) wr32(out_n, 0);
        up_complete_ov(ov, 1);
        RET(0);
    }
    ssize_t r = pread(g_saves[h - 1].fd, (void *)(uintptr_t)dst_addr, nb, (off_t)off);
    if (r < 0) r = 0;
    if (out_n) wr32(out_n, (uint32_t)r);
    up_complete_ov(ov, 0);
    RET(1);
}

/* UPLAY_SAVE_Write(Handle, NumBytes, const void** BufferPtr, Overlapped) */
static void UPLAY_SAVE_Write_(CPU *c)
{
    uint32_t h = AU(0), nb = AU(1);
    uint64_t buf_pp = A(2), ov = A(3);
    uint64_t src_addr = buf_pp ? rd64(buf_pp) : 0;
    if (h < 1 || h > UP_MAX_HANDLES || !g_saves[h - 1].used || !src_addr) {
        up_complete_ov(ov, 1);
        RET(0);
    }
    ssize_t w = write(g_saves[h - 1].fd, (const void *)(uintptr_t)src_addr, nb);
    up_complete_ov(ov, w >= 0 ? 0 : 1);
    RET(w >= 0 ? 1 : 0);
}

/* UPLAY_SAVE_SetName(Handle, NameUtf8) */
static void UPLAY_SAVE_SetName_(CPU *c)
{
    uint32_t h = AU(0); const char *nm = A(1) ? (const char *)AP(1) : "";
    if (h >= 1 && h <= UP_MAX_HANDLES && g_saves[h - 1].used) {
        char p[1400];
        up_name_path(g_saves[h - 1].slot, p, sizeof p);
        FILE *f = fopen(p, "wb");
        if (f) { fputs(nm, f); fclose(f); }
    }
    RET(1);
}

/* UPLAY_SAVE_Remove(SlotId, Overlapped) */
static void UPLAY_SAVE_Remove_(CPU *c)
{
    uint32_t slot = AU(0); uint64_t ov = A(1);
    char p[1400];
    up_save_path(slot, p, sizeof p); unlink(p);
    up_name_path(slot, p, sizeof p); unlink(p);
    up_complete_ov(ov, 0);
    RET(1);
}

/* UPLAY_SAVE_GetSavegames(UPLAY_SAVE_GameList** aOutGamesList, UPLAY_Overlapped* aOverlapped)
 * UPLAY_SAVE_Game { uint32_t id; uint32_t pad; const char* nameUtf8; uint32_t size; uint32_t pad2; } (24 bytes)
 * UPLAY_SAVE_GameList { uint32_t num; uint32_t pad; UPLAY_SAVE_Game** list; } (16 bytes) */
static void UPLAY_SAVE_GetSavegames_(CPU *c)
{
    uint64_t out_list = A(0), ov = A(1);
    DIR *d = opendir(up_savedir());
    uint32_t slots[64], sizes[64], count = 0;
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) && count < 64) {
            unsigned s = 0;
            if (sscanf(de->d_name, "%u.save", &s) == 1) {
                char p[1400];
                snprintf(p, sizeof p, "%s/%s", up_savedir(), de->d_name);
                struct stat st;
                if (stat(p, &st) == 0 && st.st_size > 0) {
                    slots[count] = s;
                    sizes[count] = (uint32_t)st.st_size;
                    count++;
                }
            }
        }
        closedir(d);
    }
    uint8_t *gl = calloc(1, 16 + count * 8 + count * 24 + count * 128);
    wr32((uint64_t)(uintptr_t)gl, count);
    uint64_t ptr_arr = (uint64_t)(uintptr_t)(gl + 16);
    uint64_t structs = ptr_arr + count * 8;
    uint64_t names = structs + count * 24;
    wr64((uint64_t)(uintptr_t)(gl + 8), count ? ptr_arr : 0);
    for (uint32_t i = 0; i < count; i++) {
        uint64_t item = structs + i * 24;
        uint64_t nbuf = names + i * 128;
        char np[1400];
        up_name_path(slots[i], np, sizeof np);
        FILE *f = fopen(np, "rb");
        if (f) {
            size_t r = fread((void *)(uintptr_t)nbuf, 1, 127, f);
            ((char *)(uintptr_t)nbuf)[r] = 0;
            fclose(f);
        } else {
            snprintf((char *)(uintptr_t)nbuf, 128, "Save %u", slots[i]);
        }
        wr64(ptr_arr + i * 8, item);
        wr32(item + 0, slots[i]);
        wr64(item + 8, nbuf);
        wr32(item + 16, sizes[i]);
    }
    if (out_list) wr64(out_list, (uint64_t)(uintptr_t)gl);
    up_complete_ov(ov, 0);
    w64_log("[uplay] SAVE_GetSavegames -> %u saves", count);
    RET(1);
}

/* ---- offline stubs for friends / party / overlay / achievements / rewards / metadata ---- */
static void up_ret0_(CPU *c) { RET(0); }
static void up_ret1_(CPU *c) { RET(1); }
static void up_empty_list_ov_(CPU *c)
{
    if (A(0)) { uint64_t *l = calloc(2, sizeof(uint64_t)); wr64(A(0), (uint64_t)(uintptr_t)l); }
    up_complete_ov(A(1), 0);
    RET(1);
}
static void up_ov_ok_a1_(CPU *c) { up_complete_ov(A(1), 0); RET(1); }
static void up_ov_ok_a2_(CPU *c) { up_complete_ov(A(2), 0); RET(1); }
static void UPLAY_FRIENDS_GetFriendList_(CPU *c)
{
    if (A(1)) { uint64_t *l = calloc(2, sizeof(uint64_t)); wr64(A(1), (uint64_t)(uintptr_t)l); }
    RET(1);
}
static void UPLAY_ACH_GetAchievements_(CPU *c)
{
    if (A(2)) { uint64_t *l = calloc(2, sizeof(uint64_t)); wr64(A(2), (uint64_t)(uintptr_t)l); }
    up_complete_ov(A(3), 0);
    RET(1);
}

static const w64_export_t uplay_r1_exports[] = {
#define UP(n, fn) { "uplay_r1_loader64.dll", #n, fn }
    UP(UPLAY_Startup, UPLAY_Startup_),
    UP(UPLAY_Quit, UPLAY_Quit_),
    UP(UPLAY_Update, UPLAY_Update_),
    UP(UPLAY_Release, UPLAY_Release_),
    UP(UPLAY_GetLastError, UPLAY_GetLastError_),
    UP(UPLAY_GetNextEvent, UPLAY_GetNextEvent_),
    UP(UPLAY_PeekNextEvent, UPLAY_PeekNextEvent_),
    UP(UPLAY_HasOverlappedOperationCompleted, UPLAY_HasOverlappedOperationCompleted_),
    UP(UPLAY_GetOverlappedOperationResult, UPLAY_GetOverlappedOperationResult_),
    UP(UPLAY_USER_IsOwned, UPLAY_USER_IsOwned_),
    UP(UPLAY_USER_IsInOfflineMode, UPLAY_USER_IsInOfflineMode_),
    UP(UPLAY_USER_IsConnected, UPLAY_USER_IsConnected_),
    UP(UPLAY_USER_GetUsernameUtf8, UPLAY_USER_GetUsernameUtf8_),
    UP(UPLAY_USER_GetAccountIdUtf8, UPLAY_USER_GetAccountIdUtf8_),
    UP(UPLAY_USER_GetEmailUtf8, UPLAY_USER_GetEmailUtf8_),
    UP(UPLAY_USER_GetTicketUtf8, UPLAY_USER_GetTicketUtf8_),
    UP(UPLAY_USER_GetCdKeyUtf8, UPLAY_USER_GetCdKeyUtf8_),
    UP(UPLAY_USER_GetCdKeys, UPLAY_USER_GetCdKeys_),
    UP(UPLAY_USER_SetGameSession, UPLAY_USER_SetGameSession_),
    UP(UPLAY_USER_ClearGameSession, UPLAY_USER_ClearGameSession_),
    UP(UPLAY_INSTALLER_Init, UPLAY_INSTALLER_Init_),
    UP(UPLAY_INSTALLER_AreChunksInstalled, UPLAY_INSTALLER_AreChunksInstalled_),
    UP(UPLAY_INSTALLER_GetLanguageUtf8, UPLAY_INSTALLER_GetLanguageUtf8_),
    UP(UPLAY_INSTALLER_UpdateInstallOrder, UPLAY_INSTALLER_UpdateInstallOrder_),
    UP(UPLAY_INSTALLER_GetChunkIdsFromTag, UPLAY_INSTALLER_GetChunkIdsFromTag_),
    UP(UPLAY_INSTALLER_ReleaseChunkIdList, UPLAY_INSTALLER_ReleaseChunkIdList_),
    UP(UPLAY_SAVE_Open, UPLAY_SAVE_Open_),
    UP(UPLAY_SAVE_Close, UPLAY_SAVE_Close_),
    UP(UPLAY_SAVE_Read, UPLAY_SAVE_Read_),
    UP(UPLAY_SAVE_Write, UPLAY_SAVE_Write_),
    UP(UPLAY_SAVE_SetName, UPLAY_SAVE_SetName_),
    UP(UPLAY_SAVE_Remove, UPLAY_SAVE_Remove_),
    UP(UPLAY_SAVE_GetSavegames, UPLAY_SAVE_GetSavegames_),
    UP(UPLAY_ACH_EarnAchievement, up_ov_ok_a1_),
    UP(UPLAY_ACH_GetAchievementImage, up_ov_ok_a2_),
    UP(UPLAY_ACH_GetAchievements, UPLAY_ACH_GetAchievements_),
    UP(UPLAY_ACH_Write, up_ret1_),
    UP(UPLAY_AVATAR_Get, up_ret0_),
    UP(UPLAY_FRIENDS_AddToBlackList, up_ov_ok_a1_),
    UP(UPLAY_FRIENDS_DisableFriendMenuItem, up_ret1_),
    UP(UPLAY_FRIENDS_EnableFriendMenuItem, up_ret1_),
    UP(UPLAY_FRIENDS_GetFriendList, UPLAY_FRIENDS_GetFriendList_),
    UP(UPLAY_FRIENDS_Init, up_ret1_),
    UP(UPLAY_FRIENDS_InviteToGame, up_ret1_),
    UP(UPLAY_FRIENDS_IsBlackListed, up_ret0_),
    UP(UPLAY_FRIENDS_IsFriend, up_ret0_),
    UP(UPLAY_FRIENDS_RequestFriendship, up_ov_ok_a1_),
    UP(UPLAY_FRIENDS_ShowFriendSelectionUI, up_ret1_),
    UP(UPLAY_METADATA_ClearContinuousTag, up_ret1_),
    UP(UPLAY_METADATA_SetContinuousTag, up_ret1_),
    UP(UPLAY_METADATA_SetSingleEventTag, up_ret1_),
    UP(UPLAY_OVERLAY_SetShopUrl, up_ret1_),
    UP(UPLAY_OVERLAY_Show, up_ret1_),
    UP(UPLAY_PARTY_DisablePartyMemberMenuItem, up_ret1_),
    UP(UPLAY_PARTY_EnablePartyMemberMenuItem, up_ret1_),
    UP(UPLAY_PARTY_GetFullMemberList, up_ret0_),
    UP(UPLAY_PARTY_GetId, up_ret0_),
    UP(UPLAY_PARTY_GetInGameMemberList, up_ret0_),
    UP(UPLAY_PARTY_Init, up_ret1_),
    UP(UPLAY_PARTY_InvitePartyToGame, up_ret1_),
    UP(UPLAY_PARTY_InviteToParty, up_ret1_),
    UP(UPLAY_PARTY_IsInParty, up_ret0_),
    UP(UPLAY_PARTY_IsPartyLeader, up_ret0_),
    UP(UPLAY_PARTY_PromoteToLeader, up_ret1_),
    UP(UPLAY_PARTY_RespondToGameInvite, up_ret1_),
    UP(UPLAY_PARTY_SetGuest, up_ret1_),
    UP(UPLAY_PARTY_SetUserData, up_ret1_),
    UP(UPLAY_PARTY_ShowGameInviteOverlayUI, up_ret1_),
    UP(UPLAY_WIN_GetRewards, up_empty_list_ov_),
    UP(UPLAY_WIN_RefreshActions, up_ret1_),
#undef UP
    { 0 }
};

__attribute__((constructor(105))) static void uplay_r1_init(void) { w64_register(uplay_r1_exports); }
