// H9 -- the whisper.cpp functions the model calls, in the slim engine
// (headless/CMakeLists.txt, CUTMACHINE_SLIM), which does not link
// whisper.cpp: a project reaches it transcribed. No model loads, so
// Transcription.cc refuses before it decodes anything; the rest answer
// nothing, should a caller get past that.
#include "whisper.h"

extern "C" {

struct whisper_context_params whisper_context_default_params(void) {
    return {};
}

struct whisper_full_params whisper_full_default_params(
    enum whisper_sampling_strategy) {
    return {};
}

struct whisper_context* whisper_init_from_file_with_params(
    const char*, struct whisper_context_params) {
    return nullptr;
}

struct whisper_state* whisper_init_state(struct whisper_context*) {
    return nullptr;
}

void whisper_free(struct whisper_context*) {}

void whisper_free_state(struct whisper_state*) {}

int whisper_full_with_state(struct whisper_context*, struct whisper_state*,
                            struct whisper_full_params, const float*, int) {
    return -1;
}

int whisper_full_n_segments_from_state(struct whisper_state*) { return 0; }

int whisper_full_n_tokens_from_state(struct whisper_state*, int) { return 0; }

int64_t whisper_full_get_segment_t1_from_state(struct whisper_state*, int) {
    return 0;
}

whisper_token_data whisper_full_get_token_data_from_state(struct whisper_state*,
                                                          int, int) {
    return {};
}

const char* whisper_full_get_token_text_from_state(struct whisper_context*,
                                                   struct whisper_state*, int,
                                                   int) {
    return "";
}

int whisper_full_lang_id_from_state(struct whisper_state*) { return -1; }

const char* whisper_lang_str(int) { return nullptr; }

whisper_token whisper_token_eot(struct whisper_context*) { return 0; }

const char* whisper_token_to_str(struct whisper_context*, whisper_token) {
    return "";
}

}  // extern "C"
