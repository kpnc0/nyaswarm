#define _POSIX_C_SOURCE 200809L
#include "nya_provider.h"
#include "nya_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int provider_requires_key(const nya_ecosystem *eco, const char *provider_id,
                                 const nya_provider_cfg *prov, char *missing_hint,
                                 size_t hint_cap) {
    if (eco && provider_id) {
        for (size_t i = 0; i < eco->api_count; i++) {
            if (nya_strcasecmp(eco->api_keys[i].provider_id, provider_id) == 0) {
                const char *raw = eco->api_keys[i].api_key_raw;
                if (raw[0] == '$') {
                    snprintf(missing_hint, hint_cap, "env var %.48s (from %.48s/api.json)",
                             raw + 1, eco->base_dir);
                    return 1;
                }
                if (strncmp(raw, "env:", 4) == 0) {
                    snprintf(missing_hint, hint_cap, "env var %.48s (from %.48s/api.json)",
                             raw + 4, eco->base_dir);
                    return 1;
                }
                if (raw[0] == '\0') return 0; /* Explicit empty key => unauthenticated */
                return 1;
            }
        }
    }
    if (prov && prov->env_key[0]) {
        snprintf(missing_hint, hint_cap, "%s", prov->env_key);
        return 1;
    }
    return 0;
}

static void build_auth_value(const char *prefix, const char *key, nya_buf *out) {
    nya_buf_init(out);
    if (key && key[0]) {
        if (prefix && prefix[0]) nya_buf_append_str(out, prefix);
        nya_buf_append_str(out, key);
    }
}

int nya_catalog_refresh_provider(nya_ecosystem *eco, const char *provider_id,
                                 char *err, size_t err_cap) {
    const nya_provider_cfg *prov = nya_ecosystem_find_provider(eco, provider_id);
    if (!prov || !prov->models_url[0]) {
        if (err && err_cap) snprintf(err, err_cap, "Provider '%s' has no models_url",
                                     provider_id ? provider_id : "");
        return -1;
    }

    const char *auth_hdr = NULL, *auth_prefix = NULL;
    const char *key = nya_ecosystem_resolve_api_key(eco, provider_id, &auth_hdr, &auth_prefix);
    char hint[128] = "";
    if (!key && provider_requires_key(eco, provider_id, prov, hint, sizeof(hint))) {
        if (err && err_cap) snprintf(err, err_cap, "Missing API key (%s)", hint);
        return -1;
    }

    nya_buf auth_val;
    build_auth_value(auth_prefix, key, &auth_val);

    nya_http_result res;
    int rc = nya_http_request("GET", prov->models_url, auth_hdr, auth_val.data, prov,
                              "application/json", NULL, 0, NULL, NULL, NULL, NULL, &res);
    nya_buf_free(&auth_val);
    if (rc != 0 || res.http_status >= 400) {
        if (err && err_cap) {
            snprintf(err, err_cap, "%.250s",
                     res.error[0] ? res.error : "HTTP error fetching models");
        }
        nya_http_result_free(&res);
        return -1;
    }

    char jerr[128];
    nya_json_val *root = nya_json_parse(res.body.data, jerr, sizeof(jerr));
    nya_http_result_free(&res);
    if (!root) {
        if (err && err_cap) snprintf(err, err_cap, "JSON parse error: %s", jerr);
        return -1;
    }

    const nya_json_val *data = nya_json_get(root, "data");
    if (data && data->type == NYA_JSON_ARRAY) {
        size_t n = nya_json_arr_len(data);
        for (size_t i = 0; i < n; i++) {
            const nya_json_val *m = nya_json_arr_get(data, i);
            const char *id = nya_json_get_str(m, "id");
            if (!id || !id[0]) continue;
            if (strstr(id, "whisper") || strstr(id, "orpheus") || strstr(id, "prompt-guard")) {
                continue;
            }
            nya_model_cfg mc;
            memset(&mc, 0, sizeof(mc));
            snprintf(mc.provider_id, sizeof(mc.provider_id), "%.63s", prov->id);
            snprintf(mc.id, sizeof(mc.id), "%.127s", id);
            const char *name = nya_json_get_str(m, "name");
            snprintf(mc.name, sizeof(mc.name), "%.127s", (name && name[0]) ? name : id);
            mc.stream = prov->default_stream;
            mc.tools = prov->default_tools;
            mc.reasoning = prov->default_reasoning;
            snprintf(mc.reasoning_mode, sizeof(mc.reasoning_mode), "%.31s", prov->reasoning_mode);
            snprintf(mc.reasoning_effort, sizeof(mc.reasoning_effort), "%.31s", prov->reasoning_effort);
            mc.preserve_reasoning_details = prov->preserve_reasoning_details;
            mc.temperature = prov->default_temperature;
            mc.top_p = prov->default_top_p;
            mc.max_tokens = prov->default_max_tokens;
            mc.from_live_api = 1;

            const nya_json_val *in_mod = nya_json_get(m, "input_modalities");
            if (in_mod && in_mod->type == NYA_JSON_ARRAY) {
                for (size_t j = 0; j < nya_json_arr_len(in_mod); j++) {
                    const nya_json_val *mv = nya_json_arr_get(in_mod, j);
                    if (mv && mv->type == NYA_JSON_STR && strcmp(mv->u.string, "image") == 0) {
                        mc.vision = 1;
                    }
                }
            }
            const nya_json_val *feats = nya_json_get(m, "supported_features");
            if (feats && feats->type == NYA_JSON_ARRAY) {
                int has_tools = 0, has_reas = 0;
                for (size_t j = 0; j < nya_json_arr_len(feats); j++) {
                    const nya_json_val *fv = nya_json_arr_get(feats, j);
                    if (fv && fv->type == NYA_JSON_STR) {
                        if (strcmp(fv->u.string, "tools") == 0) has_tools = 1;
                        if (strcmp(fv->u.string, "reasoning") == 0) has_reas = 1;
                    }
                }
                mc.tools = has_tools;
                mc.reasoning = has_reas;
            }
            nya_ecosystem_upsert_live_model(eco, &mc);
        }
    }
    nya_json_free(root);
    return 0;
}

void nya_chat_response_free(nya_chat_response *r) {
    if (!r) return;
    free(r->content);
    free(r->reasoning);
    free(r->reasoning_raw_json);
    free(r->tool_calls_json);
    memset(r, 0, sizeof(*r));
}

typedef struct {
    int eff_stream;
    int eff_tools;
    int eff_reasoning;
    const char *reasoning_mode;
    const char *reasoning_effort;
    int preserve_reasoning_details;
    double temperature;
    double top_p;
    int max_tokens;
    const char *extra_body_json;
} eff_cfg;

static void resolve_eff_cfg(const nya_provider_cfg *prov, const nya_model_cfg *mcfg,
                            const nya_chat_opts *opts, eff_cfg *out) {
    memset(out, 0, sizeof(*out));
    int m_stream = mcfg ? mcfg->stream : (prov ? prov->default_stream : 1);
    int m_tools = mcfg ? mcfg->tools : (prov ? prov->default_tools : 1);
    int m_reas = mcfg ? mcfg->reasoning : (prov ? prov->default_reasoning : 1);

    out->eff_stream = (opts->stream && m_stream) ? 1 : 0;
    out->eff_tools = (opts->tools_enabled && m_tools) ? 1 : 0;
    out->eff_reasoning = (opts->reasoning && m_reas) ? 1 : 0;

    out->reasoning_mode = (mcfg && mcfg->reasoning_mode[0])
                              ? mcfg->reasoning_mode
                              : (prov && prov->reasoning_mode[0] ? prov->reasoning_mode : "none");
    out->reasoning_effort = (mcfg && mcfg->reasoning_effort[0])
                                ? mcfg->reasoning_effort
                                : (prov && prov->reasoning_effort[0] ? prov->reasoning_effort : "high");
    out->preserve_reasoning_details =
        mcfg ? mcfg->preserve_reasoning_details : (prov ? prov->preserve_reasoning_details : 0);

    out->temperature = (mcfg && mcfg->temperature >= 0.0)
                           ? mcfg->temperature
                           : ((prov && prov->default_temperature >= 0.0) ? prov->default_temperature
                                                                         : opts->temperature);
    out->top_p = (mcfg && mcfg->top_p >= 0.0)
                     ? mcfg->top_p
                     : (prov ? prov->default_top_p : -1.0);
    out->max_tokens = (mcfg && mcfg->max_tokens > 0)
                          ? mcfg->max_tokens
                          : ((prov && prov->default_max_tokens > 0) ? prov->default_max_tokens
                                                                    : opts->max_tokens);
    out->extra_body_json = (mcfg && mcfg->extra_body_json) ? mcfg->extra_body_json : NULL;
}

static void append_extra_body_fields(nya_buf *out, const char *extra_obj_json) {
    if (!extra_obj_json) return;
    const char *lbrace = strchr(extra_obj_json, '{');
    const char *rbrace = strrchr(extra_obj_json, '}');
    if (!lbrace || !rbrace || rbrace <= lbrace + 1) return;
    const char *p = lbrace + 1;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    const char *end = rbrace;
    while (end > p && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\n' || end[-1] == '\r')) {
        end--;
    }
    if (end > p) {
        nya_buf_append_char(out, ',');
        nya_buf_append(out, p, (size_t)(end - p));
    }
}

static int build_embeddings_payload(const char *model, const nya_session *session,
                                    const eff_cfg *eff, nya_buf *out) {
    const nya_msg *last_user = NULL;
    for (size_t i = session->msg_count; i > 0; i--) {
        if (session->msgs[i - 1].role == NYA_ROLE_USER) {
            last_user = &session->msgs[i - 1];
            break;
        }
    }
    nya_buf inp;
    nya_buf_init(&inp);
    if (last_user && last_user->content) nya_buf_append_str(&inp, last_user->content);
    if (last_user && last_user->image_path && last_user->image_path[0]) {
        char *img_bytes = NULL;
        size_t img_len = 0;
        if (nya_load_file(last_user->image_path, &img_bytes, &img_len) == 0) {
            const char *mime = last_user->image_mime && last_user->image_mime[0]
                                   ? last_user->image_mime
                                   : nya_guess_image_mime(last_user->image_path);
            if (!mime) mime = "image/png";
            if (inp.len > 0) nya_buf_append_char(&inp, ' ');
            nya_buf_appendf(&inp, "data:%s;base64,", mime);
            nya_buf_append_base64(&inp, (const uint8_t *)img_bytes, img_len);
            free(img_bytes);
        }
    }
    nya_buf_init(out);
    nya_buf_append_str(out, "{\"model\":");
    nya_buf_append_json_str(out, model);
    nya_buf_append_str(out, ",\"input\":[");
    nya_buf_append_json_str(out, inp.data ? inp.data : "");
    nya_buf_append_char(out, ']');
    if (eff->extra_body_json) append_extra_body_fields(out, eff->extra_body_json);
    nya_buf_append_char(out, '}');
    nya_buf_free(&inp);
    return 0;
}

static int build_chat_payload(const char *model, const nya_session *session,
                              const nya_chat_opts *opts, const eff_cfg *eff, nya_buf *out) {
    nya_buf_init(out);
    nya_buf_append_str(out, "{\"model\":");
    nya_buf_append_json_str(out, model);
    nya_buf_append_str(out, ",\"messages\":[");

    int need_comma = 0;
    if (session->system_prompt && session->system_prompt[0]) {
        nya_buf_append_str(out, "{\"role\":\"system\",\"content\":");
        nya_buf_append_json_str(out, session->system_prompt);
        nya_buf_append_char(out, '}');
        need_comma = 1;
    }

    for (size_t i = 0; i < session->msg_count; i++) {
        const nya_msg *m = &session->msgs[i];
        if (need_comma) nya_buf_append_char(out, ',');
        need_comma = 1;

        nya_buf_append_str(out, "{\"role\":");
        nya_buf_append_json_str(out, nya_role_str(m->role));

        if (m->role == NYA_ROLE_USER && m->image_path && m->image_path[0]) {
            char *img_bytes = NULL;
            size_t img_len = 0;
            if (nya_load_file(m->image_path, &img_bytes, &img_len) == 0) {
                const char *mime = m->image_mime && m->image_mime[0]
                                       ? m->image_mime
                                       : nya_guess_image_mime(m->image_path);
                if (!mime) mime = "image/png";
                nya_buf_append_str(out, ",\"content\":[{\"type\":\"text\",\"text\":");
                nya_buf_append_json_str(out, m->content ? m->content : "");
                nya_buf_appendf(out, "},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:%s;base64,",
                                mime);
                nya_buf_append_base64(out, (const uint8_t *)img_bytes, img_len);
                nya_buf_append_str(out, "\"}}]");
                free(img_bytes);
            } else {
                nya_buf_append_str(out, ",\"content\":");
                nya_buf_append_json_str(out, m->content ? m->content : "");
            }
        } else {
            nya_buf_append_str(out, ",\"content\":");
            if (m->role == NYA_ROLE_ASSISTANT && (!m->content || !m->content[0]) &&
                m->tool_calls_json && m->tool_calls_json[0]) {
                nya_buf_append_str(out, "null");
            } else {
                nya_buf_append_json_str(out, m->content ? m->content : "");
            }
        }

        if (m->role == NYA_ROLE_ASSISTANT && eff->preserve_reasoning_details &&
            m->reasoning_raw_json && m->reasoning_raw_json[0]) {
            nya_buf_appendf(out, ",\"reasoning_details\":%s", m->reasoning_raw_json);
        }
        if (m->role == NYA_ROLE_ASSISTANT && m->tool_calls_json && m->tool_calls_json[0]) {
            nya_buf_appendf(out, ",\"tool_calls\":%s", m->tool_calls_json);
        }
        if (m->role == NYA_ROLE_TOOL && m->tool_call_id && m->tool_call_id[0]) {
            nya_buf_append_str(out, ",\"tool_call_id\":");
            nya_buf_append_json_str(out, m->tool_call_id);
        }
        nya_buf_append_char(out, '}');
    }

    nya_buf_append_char(out, ']');
    nya_buf_appendf(out, ",\"stream\":%s", eff->eff_stream ? "true" : "false");
    if (eff->temperature >= 0.0) {
        nya_buf_appendf(out, ",\"temperature\":%.2f", eff->temperature);
    }
    if (eff->top_p >= 0.0) {
        nya_buf_appendf(out, ",\"top_p\":%.2f", eff->top_p);
    }
    if (eff->max_tokens > 0) {
        nya_buf_appendf(out, ",\"max_tokens\":%d", eff->max_tokens);
    }
    if (eff->eff_reasoning) {
        if (strcmp(eff->reasoning_mode, "openrouter_object") == 0) {
            nya_buf_append_str(out, ",\"reasoning\":{\"enabled\":true}");
        } else if (strcmp(eff->reasoning_mode, "reasoning_effort") == 0) {
            nya_buf_append_str(out, ",\"reasoning_effort\":");
            nya_buf_append_json_str(out, eff->reasoning_effort);
        }
    }
    if (eff->eff_tools && opts->tools_schema_json && opts->tools_schema_json[0]) {
        nya_buf_appendf(out, ",\"tools\":%s", opts->tools_schema_json);
    }
    if (eff->extra_body_json) {
        append_extra_body_fields(out, eff->extra_body_json);
    }
    nya_buf_append_char(out, '}');
    return 0;
}

typedef struct {
    char *id;
    char *name;
    nya_buf args;
} sse_tc_acc;

typedef struct {
    nya_buf content;
    nya_buf reasoning;
    sse_tc_acc *tcs;
    size_t tc_count;
    int prompt_tokens;
    int completion_tokens;
    const nya_chat_opts *opts;
    int saw_sse;
    char api_err[512];
} sse_ctx;

static void extract_reasoning_details_text(const nya_json_val *rd, nya_buf *out,
                                           const nya_chat_opts *opts) {
    if (!rd) return;
    if (rd->type == NYA_JSON_STR && rd->u.string[0]) {
        nya_buf_append_str(out, rd->u.string);
        if (opts && opts->on_delta) opts->on_delta(NYA_DELTA_REASONING, rd->u.string, opts->userdata);
    } else if (rd->type == NYA_JSON_ARRAY) {
        for (size_t i = 0; i < nya_json_arr_len(rd); i++) {
            const nya_json_val *item = nya_json_arr_get(rd, i);
            const char *txt = nya_json_get_str(item, "text");
            if (!txt) txt = nya_json_get_str(item, "summary");
            if (txt && txt[0]) {
                nya_buf_append_str(out, txt);
                if (opts && opts->on_delta) opts->on_delta(NYA_DELTA_REASONING, txt, opts->userdata);
            }
        }
    } else if (rd->type == NYA_JSON_OBJ) {
        const char *txt = nya_json_get_str(rd, "text");
        if (!txt) txt = nya_json_get_str(rd, "summary");
        if (txt && txt[0]) {
            nya_buf_append_str(out, txt);
            if (opts && opts->on_delta) opts->on_delta(NYA_DELTA_REASONING, txt, opts->userdata);
        }
    }
}

static void merge_tool_calls(sse_ctx *sc, const nya_json_val *tc_arr) {
    if (!tc_arr || tc_arr->type != NYA_JSON_ARRAY) return;
    size_t n = nya_json_arr_len(tc_arr);
    for (size_t i = 0; i < n; i++) {
        const nya_json_val *item = nya_json_arr_get(tc_arr, i);
        size_t idx = (size_t)nya_json_get_num(item, "index", (double)i);
        if (idx >= 32) continue;
        if (idx >= sc->tc_count) {
            size_t new_cnt = idx + 1;
            sse_tc_acc *nt = realloc(sc->tcs, new_cnt * sizeof(sse_tc_acc));
            if (!nt) continue;
            for (size_t k = sc->tc_count; k < new_cnt; k++) {
                nt[k].id = NULL;
                nt[k].name = NULL;
                nya_buf_init(&nt[k].args);
            }
            sc->tcs = nt;
            sc->tc_count = new_cnt;
        }
        const char *id = nya_json_get_str(item, "id");
        if (id && id[0]) {
            free(sc->tcs[idx].id);
            sc->tcs[idx].id = nya_strdup(id);
        }
        const nya_json_val *fn = nya_json_get(item, "function");
        if (fn) {
            const char *fname = nya_json_get_str(fn, "name");
            if (fname && fname[0]) {
                free(sc->tcs[idx].name);
                sc->tcs[idx].name = nya_strdup(fname);
            }
            const char *fargs = nya_json_get_str(fn, "arguments");
            if (fargs) nya_buf_append_str(&sc->tcs[idx].args, fargs);
        }
    }
}

static int on_sse_line(const char *line, size_t len, void *userdata) {
    (void)len;
    sse_ctx *sc = (sse_ctx *)userdata;
    if (!line[0] || line[0] == ':') return 0;
    const char *json_str = line;
    if (strncmp(line, "data:", 5) == 0) {
        sc->saw_sse = 1;
        json_str = line + 5;
        while (*json_str == ' ') json_str++;
        if (strcmp(json_str, "[DONE]") == 0) return 0;
    } else if (line[0] != '{') {
        return 0;
    }

    char jerr[128];
    nya_json_val *root = nya_json_parse(json_str, jerr, sizeof(jerr));
    if (!root) return 0;

    const nya_json_val *err_obj = nya_json_get(root, "error");
    if (err_obj) {
        const char *emsg = nya_json_get_str(err_obj, "message");
        if (emsg) snprintf(sc->api_err, sizeof(sc->api_err), "%s", emsg);
    }

    const nya_json_val *usage = nya_json_get(root, "usage");
    if (usage) {
        int pt = (int)nya_json_get_num(usage, "prompt_tokens", 0);
        int ct = (int)nya_json_get_num(usage, "completion_tokens", 0);
        if (pt > 0) sc->prompt_tokens = pt;
        if (ct > 0) sc->completion_tokens = ct;
    }

    const nya_json_val *choices = nya_json_get(root, "choices");
    const nya_json_val *c0 = nya_json_arr_get(choices, 0);
    if (c0) {
        const nya_json_val *delta = nya_json_get(c0, "delta");
        if (!delta) delta = nya_json_get(c0, "message");
        if (delta) {
            const char *rtxt = nya_json_get_str(delta, "reasoning");
            if (!rtxt) rtxt = nya_json_get_str(delta, "reasoning_content");
            if (rtxt && rtxt[0]) {
                nya_buf_append_str(&sc->reasoning, rtxt);
                if (sc->opts->on_delta) {
                    sc->opts->on_delta(NYA_DELTA_REASONING, rtxt, sc->opts->userdata);
                }
            }
            const nya_json_val *rd = nya_json_get(delta, "reasoning_details");
            if (rd) extract_reasoning_details_text(rd, &sc->reasoning, sc->opts);

            const char *ctxt = nya_json_get_str(delta, "content");
            if (ctxt && ctxt[0]) {
                nya_buf_append_str(&sc->content, ctxt);
                if (sc->opts->on_delta) {
                    sc->opts->on_delta(NYA_DELTA_CONTENT, ctxt, sc->opts->userdata);
                }
            }

            const nya_json_val *tcs = nya_json_get(delta, "tool_calls");
            if (tcs) merge_tool_calls(sc, tcs);
        }
    }
    nya_json_free(root);
    return 0;
}

static char *serialize_accumulated_tool_calls(const sse_ctx *sc) {
    if (sc->tc_count == 0) return NULL;
    nya_buf b;
    nya_buf_init(&b);
    nya_buf_append_char(&b, '[');
    int first = 1;
    for (size_t i = 0; i < sc->tc_count; i++) {
        if (!sc->tcs[i].name || !sc->tcs[i].name[0]) continue;
        if (!first) nya_buf_append_char(&b, ',');
        first = 0;
        char fallback_id[32];
        snprintf(fallback_id, sizeof(fallback_id), "call_%zu", i + 1);
        nya_buf_append_str(&b, "{\"id\":");
        nya_buf_append_json_str(&b, sc->tcs[i].id ? sc->tcs[i].id : fallback_id);
        nya_buf_append_str(&b, ",\"type\":\"function\",\"function\":{\"name\":");
        nya_buf_append_json_str(&b, sc->tcs[i].name);
        nya_buf_append_str(&b, ",\"arguments\":");
        nya_buf_append_json_str(&b, sc->tcs[i].args.data ? sc->tcs[i].args.data : "{}");
        nya_buf_append_str(&b, "}}");
    }
    nya_buf_append_char(&b, ']');
    if (first) {
        nya_buf_free(&b);
        return NULL;
    }
    return nya_buf_detach(&b, NULL);
}

int nya_provider_chat(const nya_ecosystem *eco, const char *provider_id, const char *model_id,
                      const nya_session *session, const nya_chat_opts *opts,
                      nya_chat_response *out) {
    memset(out, 0, sizeof(*out));
    const nya_provider_cfg *prov = nya_ecosystem_find_provider(eco, provider_id);
    const nya_model_cfg *mcfg = nya_ecosystem_find_model(eco, model_id, provider_id);

    const char *chat_url = (mcfg && mcfg->chat_url[0])
                               ? mcfg->chat_url
                               : (prov ? prov->chat_url : NULL);
    if (!chat_url || !chat_url[0]) {
        snprintf(out->error, sizeof(out->error),
                 "No chat_url configured for provider '%.64s' (check %.128s/providers/*.json)",
                 provider_id ? provider_id : "", eco ? eco->base_dir : ".nyaswarm");
        return -1;
    }

    const char *auth_hdr = NULL, *auth_prefix = NULL;
    const char *key = nya_ecosystem_resolve_api_key(eco, provider_id, &auth_hdr, &auth_prefix);
    char hint[128] = "";
    if (!key && provider_requires_key(eco, provider_id, prov, hint, sizeof(hint))) {
        snprintf(out->error, sizeof(out->error),
                 "Missing API key for '%s': set %s", provider_id, hint);
        return -1;
    }

    eff_cfg eff;
    resolve_eff_cfg(prov, mcfg, opts, &eff);
    int is_embed = (mcfg && strcmp(mcfg->api_type, "embeddings") == 0);
    if (is_embed) eff.eff_stream = 0;

    nya_buf payload;
    if (is_embed) build_embeddings_payload(model_id, session, &eff, &payload);
    else build_chat_payload(model_id, session, opts, &eff, &payload);

    nya_buf auth_val;
    build_auth_value(auth_prefix, key, &auth_val);

    sse_ctx sc;
    memset(&sc, 0, sizeof(sc));
    nya_buf_init(&sc.content);
    nya_buf_init(&sc.reasoning);
    sc.opts = opts;

    int64_t t0 = nya_now_ms();
    nya_http_result hres;
    const char *accept = eff.eff_stream ? "text/event-stream" : "application/json";
    int hrc = nya_http_request("POST", chat_url, auth_hdr, auth_val.data, prov, accept,
                               payload.data, payload.len,
                               eff.eff_stream ? on_sse_line : NULL, &sc,
                               opts->on_cancel_poll, opts->userdata, &hres);
    out->latency_ms = nya_now_ms() - t0;
    out->http_status = hres.http_status;
    out->cancelled = hres.cancelled;
    nya_buf_free(&payload);
    nya_buf_free(&auth_val);

    if (hres.cancelled) {
        snprintf(out->error, sizeof(out->error), "Request cancelled by user");
        if (sc.content.len > 0) out->content = nya_buf_detach(&sc.content, NULL);
        if (sc.reasoning.len > 0) out->reasoning = nya_buf_detach(&sc.reasoning, NULL);
        goto cleanup;
    }

    if (hrc != 0 || hres.http_status >= 400) {
        if (sc.api_err[0]) {
            snprintf(out->error, sizeof(out->error), "HTTP %d: %.480s", hres.http_status, sc.api_err);
        } else if (hres.body.data && hres.body.len > 0) {
            char jerr[128];
            nya_json_val *er = nya_json_parse(hres.body.data, jerr, sizeof(jerr));
            const char *emsg = er ? nya_json_get_str(nya_json_get(er, "error"), "message") : NULL;
            if (!emsg && er) emsg = nya_json_get_str(er, "message");
            if (emsg) {
                snprintf(out->error, sizeof(out->error), "HTTP %d: %.480s", hres.http_status, emsg);
            } else {
                snprintf(out->error, sizeof(out->error), "HTTP %d: %.320s",
                         hres.http_status, hres.body.data);
            }
            nya_json_free(er);
        } else {
            snprintf(out->error, sizeof(out->error), "%s",
                     hres.error[0] ? hres.error : "HTTP request failed");
        }
        goto cleanup;
    }

    if (!eff.eff_stream || !sc.saw_sse) {
        char jerr[128];
        nya_json_val *root = nya_json_parse(hres.body.data, jerr, sizeof(jerr));
        if (!root) {
            snprintf(out->error, sizeof(out->error), "Failed to parse JSON response: %s", jerr);
            goto cleanup;
        }
        const nya_json_val *err_obj = nya_json_get(root, "error");
        if (err_obj) {
            const char *emsg = nya_json_get_str(err_obj, "message");
            snprintf(out->error, sizeof(out->error), "%s", emsg ? emsg : "Provider API error");
            nya_json_free(root);
            goto cleanup;
        }
        const nya_json_val *usage = nya_json_get(root, "usage");
        if (usage) {
            out->prompt_tokens = (int)nya_json_get_num(usage, "prompt_tokens",
                                 nya_json_get_num(usage, "total_tokens", 0));
            out->completion_tokens = (int)nya_json_get_num(usage, "completion_tokens", 0);
        }
        if (is_embed) {
            const nya_json_val *data = nya_json_get(root, "data");
            const nya_json_val *d0 = nya_json_arr_get(data, 0);
            const nya_json_val *emb = d0 ? nya_json_get(d0, "embedding") : NULL;
            size_t dim = nya_json_arr_len(emb);
            nya_buf eb;
            nya_buf_init(&eb);
            nya_buf_appendf(&eb, "Embedding vector (dim=%zu): [", dim);
            for (size_t k = 0; k < dim && k < 6; k++) {
                const nya_json_val *v = nya_json_arr_get(emb, k);
                if (k > 0) nya_buf_append_str(&eb, ", ");
                nya_buf_appendf(&eb, "%.5f", (v && v->type == NYA_JSON_NUM) ? v->u.number : 0.0);
            }
            if (dim > 6) nya_buf_append_str(&eb, ", ...");
            nya_buf_append_char(&eb, ']');
            out->content = nya_buf_detach(&eb, NULL);
            if (opts->on_delta && opts->stream) {
                opts->on_delta(NYA_DELTA_CONTENT, out->content, opts->userdata);
            }
            nya_json_free(root);
            goto cleanup;
        }
        const nya_json_val *choices = nya_json_get(root, "choices");
        const nya_json_val *c0 = nya_json_arr_get(choices, 0);
        const nya_json_val *msg = c0 ? nya_json_get(c0, "message") : NULL;
        if (msg) {
            const char *ctxt = nya_json_get_str(msg, "content");
            if (ctxt) {
                out->content = nya_strdup(ctxt);
                if (opts->on_delta && eff.eff_stream) {
                    opts->on_delta(NYA_DELTA_CONTENT, ctxt, opts->userdata);
                }
            }
            const char *rtxt = nya_json_get_str(msg, "reasoning");
            if (!rtxt) rtxt = nya_json_get_str(msg, "reasoning_content");
            const nya_json_val *rd = nya_json_get(msg, "reasoning_details");
            if (rtxt && rtxt[0]) {
                out->reasoning = nya_strdup(rtxt);
            } else if (rd) {
                nya_buf rbuf;
                nya_buf_init(&rbuf);
                extract_reasoning_details_text(rd, &rbuf, NULL);
                if (rbuf.len > 0) out->reasoning = nya_buf_detach(&rbuf, NULL);
                else nya_buf_free(&rbuf);
            }
            if (rd) {
                nya_buf rraw;
                nya_buf_init(&rraw);
                if (nya_json_stringify(rd, &rraw, 0, 0) == 0) {
                    out->reasoning_raw_json = nya_buf_detach(&rraw, NULL);
                } else {
                    nya_buf_free(&rraw);
                }
            }
            const nya_json_val *tcs = nya_json_get(msg, "tool_calls");
            if (tcs && tcs->type == NYA_JSON_ARRAY && nya_json_arr_len(tcs) > 0) {
                nya_buf tbuf;
                nya_buf_init(&tbuf);
                if (nya_json_stringify(tcs, &tbuf, 0, 0) == 0) {
                    out->tool_calls_json = nya_buf_detach(&tbuf, NULL);
                } else {
                    nya_buf_free(&tbuf);
                }
            }
        }
        nya_json_free(root);
    } else {
        out->content = nya_buf_detach(&sc.content, NULL);
        if (sc.reasoning.len > 0) out->reasoning = nya_buf_detach(&sc.reasoning, NULL);
        out->tool_calls_json = serialize_accumulated_tool_calls(&sc);
        out->prompt_tokens = sc.prompt_tokens;
        out->completion_tokens = sc.completion_tokens;
    }

cleanup:
    nya_buf_free(&sc.content);
    nya_buf_free(&sc.reasoning);
    for (size_t i = 0; i < sc.tc_count; i++) {
        free(sc.tcs[i].id);
        free(sc.tcs[i].name);
        nya_buf_free(&sc.tcs[i].args);
    }
    free(sc.tcs);
    nya_http_result_free(&hres);
    return (out->error[0] == '\0' && !out->cancelled) ? 0 : -1;
}
