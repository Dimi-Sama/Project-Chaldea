#ifndef FGO_TITLE_SERVICE_H
#define FGO_TITLE_SERVICE_H
#include "arcade_service.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_TITLE_SERVICE_VERSION=1,FGO_TITLE_PAGE_ROWS=500,FGO_TITLE_CACHE_BYTES=64,
       FGO_TITLE_ROW_BYTES=65536,FGO_TITLE_CATALOG_BYTES=16*1024*1024,
       FGO_TITLE_TABLE_ROWS=100000,FGO_TITLE_PROFILE_BYTES=1024*1024 };
typedef struct fgo_title_service fgo_title_service;
/* Opaque supplied catalog row, not a recovered guest row/JSON/wire ABI. Open
   copies descriptors and every byte. No built-in/proprietary/default content. */
typedef struct { const uint8_t *data; uint32_t bytes; } fgo_title_row;
typedef struct { uint32_t supplied,count; const fgo_title_row *rows; } fgo_title_table;
typedef struct {
    uint32_t interface_version,catalog_schema;
    const char *last_cache_load_time; /* copied, nonempty bounded ASCII metadata */
    fgo_title_table tables[3];       /* 0 word,1 plate,2 integrated; all supplied */
} fgo_title_desc;
typedef struct { int32_t req_title_type; int64_t received_size; } fgo_title_setting_request;
typedef struct { const fgo_title_row *rows; uint32_t count; } fgo_title_list;
typedef struct {
    uint32_t cmd_result,is_completed;
    const char *last_cache_load_time;
    fgo_title_list title_word_setting_list,title_plate_setting_list,title_integrated_setting_list;
} fgo_title_setting_response;
/* Direct local typed dispatch/fixture seam ONLY: no guest HTTP hook, transport
   codec, authentication result, card/member identity or game-profile schema.
   Immutable views borrow this service until close; caller synchronizes close.
   Reference: local ARTEMiS title_settings.py:54-74, index.py:22010-22042.
   Default missing request fields are decoder responsibility (-1 and0); this
   API consumes already-typed values. Negative received_size clamps to0. */
fgo_status fgo_title_service_open(const fgo_title_desc *,fgo_title_service **);
fgo_status fgo_title_get_title_setting(const fgo_title_service *,const fgo_title_setting_request *,fgo_title_setting_response *);
/* Version1 direct semantic registry. Unknown commands remain UNAVAILABLE and
   leave output unchanged; no HTTP/codec/remote/authentication fallback. */
fgo_status fgo_title_dispatch(const fgo_title_service *,const char *command,const fgo_title_setting_request *,fgo_title_setting_response *);
void fgo_title_service_close(fgo_title_service *);

/* Owned opaque aggregate repository, NOT the title's guest profile ABI.
   Storage is borrowed until close, in an already-selected owned local profile
   namespace (e.g. arcade_durable_storage). One fixed title.profile key contains
   one versioned whole aggregate; no credential-derived key or path.
   Provider write must atomically commit the whole blob on OK. Crash recovery/
   durability are provider contracts, not properties invented by this wrapper.
   Calls serialized by caller; callback reentry rejects. */
typedef struct fgo_title_profile_repository fgo_title_profile_repository;
typedef struct { uint32_t interface_version,payload_schema; uint64_t max_payload_bytes;
                 fgo_arcade_storage storage; } fgo_title_profile_desc;
fgo_status fgo_title_profile_open(const fgo_title_profile_desc *,fgo_title_profile_repository **);
fgo_status fgo_title_profile_load(fgo_title_profile_repository *,void *,uint64_t capacity,uint64_t *bytes);
fgo_status fgo_title_profile_save(fgo_title_profile_repository *,const void *,uint64_t bytes);
fgo_status fgo_title_profile_close(fgo_title_profile_repository *);

/* Reserved ordinary content/localization providers. No implementation/patch,
   archive decoder or reference asset mutation. UNAVAILABLE override means the
   caller may use its original content source; malformed/access errors do not
   silently fall back. Borrowed provider lifetime is owned by the future caller. */
typedef struct { uint32_t interface_version; void *user;
    fgo_status (*read_resource)(void *,const char *logical_name,void *,uint64_t capacity,uint64_t *bytes);
} fgo_title_content_source;
typedef struct { uint32_t interface_version; void *user;
    fgo_status (*resolve_override)(void *,const char *logical_name,const char *locale,char *override_name,uint64_t capacity);
} fgo_title_localization_source;
#ifdef __cplusplus
}
#endif
#endif
