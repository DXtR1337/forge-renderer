// SPDX-License-Identifier: MIT
#include "film.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

namespace forge::film {
namespace {
using std::runtime_error;

// One tool, compact receipts. Clients can keep sending small shot edits.
// Project paths, runtime limits, shaders, libraries and codec flags are not model-controlled.
constexpr char tool[] = R"tool({
"name":"forge_film",
"description":"3D film. Send project once {id:'a',path:'film',seconds:2,orbit:[0,80]} or {fps,size:[w,h],shots:[...]}. Scene keeper, kite, meridian, chronometer, eclipse, OBJ, GLB (camera, clip by name), .forge or Stage PNG. Path film=fast, hybrid=soft shadows, packed=full tracing, ink=drawn, ink:{line:1.4,hold:3}. Animate zoom/orbit/roll/focus/fstop/ev/light by value, pair or {to,last}. Track core, lamp or XYZ. macro:[x,y,scale,frame] picks original surface (defaults 3x, frame 0). Place with at:[x,y]. XY in 0..1 from top left. Null clears. Scout checks framing. Film reuses frames.",
"inputSchema":{"type":"object","additionalProperties":false,"properties":{
"project":{"type":["string","object"]},
"action":{"type":"string","enum":["plan","scout","preview","compare","film","save","show","undo"]},
"edit":{"type":"object","description":"{id:'a',light:{to:0.2,last:12}}"},
"batch":{"type":"array","items":{"type":"object"},"description":"1-32 edit/add/drop/order operations, one action"},
"add":{"type":"object","description":"Shot or {from:'a',id:'b',trim:[108,120],reverse:true}"},
"drop":{"type":"string"},
"order":{"type":"array","items":{"type":"string"}},
"try":{"type":"array","items":{"type":"object"},"description":"2-6 patches for only at local frame. Pick 1-6 later."},
"pick":{"type":"integer"},"frame":{"type":"integer"},
"only":{"type":"string"},"draft":{"type":"boolean"},
"range":{"type":"array","items":{"type":"integer"},"description":"[start,end)"},
"meter":{"type":"object","description":"CPU {file:'frame.fneg',box:[x,y,w,h],ev:0.4,protect:[box,...]} or set a,b. Optional tolerance, step, save:true writes grade JSON."}
}}})tool";

string imageData(std::istream& in) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    string result;
    u8 p[3];
    for (;;) {
        p[1] = p[2] = 0;
        in.read(reinterpret_cast<char*>(p), 3);
        auto n = in.gcount();
        if (!n)
            break;
        result += alphabet[p[0] >> 2];
        result += alphabet[((p[0] & 3) << 4) + (p[1] >> 4)];
        result += n > 1 ? alphabet[((p[1] & 15) << 2) + (p[2] >> 6)] : '=';
        result += n > 2 ? alphabet[p[2] & 63] : '=';
    }
    if (in.bad() || !in.eof())
        throw runtime_error("Cannot read preview");
    return result;
}
Json fail(const string& why) {
    auto err = Json::object();
    err["ok"] = false;
    err["error"] = why;
    return err;
}
bool flag(const Json& args, const string& name) {
    if (!args.has(name))
        return false;
    if (args.at(name).type != Json::Bool)
        throw runtime_error(name + " must be boolean");
    return args.at(name).str == "true";
}
Json loadProject(const Json& p, const fs::path& root) {
    if (p.type == Json::Object)
        return p;
    auto path = localAsset(root, p.text("project"));
    if (path.extension() != ".json" || path.parent_path() != fs::canonical(root))
        throw runtime_error("Choose a JSON file in the project root");
    std::ifstream file(path, std::ios::binary);
    return Json::parse(readJson(file));
}
Json& selectShot(Json& project, const string& id) {
    Json* shot = nullptr;
    if (project.has("shots")) {
        auto& rows = project["shots"].list;
        for (size_t j = 0; j < rows.size(); ++j)
            if ((id.empty() && rows.size() == 1) || rows[j].get("id", std::to_string(j + 1)) == id)
                shot = &rows[j];
    } else if (id.empty() || project.get("id", "1") == id)
        shot = &project;
    if (!shot || shot->type != Json::Object)
        throw runtime_error("Supply edit.id of an existing shot");
    return *shot;
}
void change(Json& shot, const Json& delta) {
    for (auto& pair : delta.fields) {
        if (pair.first == "id")
            continue;
        if (pair.second.type == Json::Null)
            shot.fields.erase(pair.first);
        else
            shot[pair.first] = pair.second;
    }
}
void edit(Json& project, const Json& delta, Job& job) {
    if (delta.type != Json::Object)
        throw runtime_error("edit must be a shot patch");
    string id = delta.get("id", "");
    auto& shot = selectShot(project, id);
    if (job.mode == "compare") {
        job.prior = shot;
        job.only = id;
    }
    change(shot, delta);
}
// Edit a short excerpt without resending the timeline or resampling the source clock.
// Keep stable names even if the request edits and reorders unnamed shots together.
void splice(Json& project, const Json& args) {
    bool fresh = project.type == Json::Null;
    if (fresh)
        project = Json::object();
    if (project.type != Json::Object)
        throw runtime_error("Expected a shot or project");
    if (!project.has("shots")) {
        Json first = std::move(project);
        project = Json::object();
        project["shots"] = Json::array();
        if (!fresh)
            project["shots"].list.push_back(std::move(first));
    }
    if (project.at("shots").type != Json::List)
        throw runtime_error("shots must be an array");
    auto& shots = project["shots"].list;
    std::set<string> names;
    for (size_t j = 0; j < shots.size(); ++j) {
        auto id = shots[j].get("id", std::to_string(j + 1));
        if (!names.insert(id).second)
            throw runtime_error("Duplicate shot id");
        shots[j]["id"] = id;
    }
    auto find = [&](const string& id) {
        auto it = std::find_if(shots.begin(), shots.end(),
                               [&](const Json& s) { return s.at("id").str == id; });
        if (it == shots.end())
            throw runtime_error("Unknown shot id " + id.substr(0, 64));
        return it;
    };
    if (args.has("add")) {
        const auto& delta = args.at("add");
        if (delta.type != Json::Object)
            throw runtime_error("add must be a shot");
        Json shot = delta.has("from") ? *find(delta.at("from").text("from")) : Json::object();
        string id = delta.get("id", "");
        if (!delta.has("id")) {
            for (size_t i = shots.size()+1; ; ++i)
                if (!names.count(std::to_string(i))) {
                    id = std::to_string(i);
                    break;
                }
        }
        if (id.empty() || !names.insert(id).second)
            throw runtime_error("Give the new shot a unique id");
        shot["id"] = id;
        for (auto& pair : delta.fields) {
            if (pair.first == "id" || pair.first == "from")
                continue;
            if (pair.second.type == Json::Null)
                shot.fields.erase(pair.first);
            else
                shot[pair.first] = pair.second;
        }
        shots.push_back(std::move(shot));
    }
    if (args.has("drop"))
        shots.erase(find(args.at("drop").text("drop")));
}

void order(Json& project, const Json& ids) {
    if (ids.type != Json::List || !project.has("shots") || ids.list.size() != project.at("shots").list.size())
        throw runtime_error("order must list all shot ids once");
    auto& shots = project["shots"].list;
    std::map<string, size_t> source;
    for (size_t j = 0; j < shots.size(); ++j) {
        string id = shots[j].get("id", std::to_string(j + 1));
        source[id] = j;
        shots[j]["id"] = id;
    }
    std::vector<Json> next;
    for (auto& id : ids.list) {
        auto it = source.find(id.text("order"));
        if (it == source.end())
            throw runtime_error("Unknown or duplicate shot id");
        next.push_back(std::move(shots[it->second]));
        source.erase(it);
    }
    shots = std::move(next);
}

void mutate(Json& next, const Json& op, Job& job) {
    if (op.has("add") || op.has("drop"))
        splice(next, op);
    if (op.has("edit"))
        edit(next, op.at("edit"), job);
    if (op.has("order"))
        order(next, op.at("order"));
    if (next.dump().size() > 1048576u)
        throw runtime_error("Project exceeds 1 MiB");
}

struct Session {
    Job config;
    string thumbnail;
    Json project, backup;
    int state = 0;
    std::vector<Json> choices;
    Json audition(const Json& args) {
        choices.clear();
        args.only("alternatives", {"try","only","frame"});
        const auto& group = args.at("try");
        if (group.type != Json::List || group.list.size() < 2 || group.list.size() > 6)
            throw runtime_error("Use try with 2 to 6 shot patches");
        if (project.type != Json::Object)
            throw runtime_error("Supply project first");
        const auto id = args.get("only","");
        const auto& base = selectShot(project,id);
        Job job = config;
        job.mode = "preview";
        job.alternatives = true;
        job.at = args.getInt("frame",-1,0,215999);
        job.audio.clear();
        job.bounded = true;
        job.charge = [this](U64 n) { config.budget -= n; };
        Json preview = Json::object();
        if (project.has("shots"))
            for (const auto& field : project.fields)
                if (field.first != "shots")
                    preview[field.first] = field.second;
        preview["shots"] = Json::array();
        std::vector<Json> offered;
        for (auto patch : group.list) {
            if (patch.type != Json::Object || patch.has("id"))
                throw runtime_error("Use only to choose the shot. Supply alternatives without id");
            if (!id.empty())
                patch["id"] = id;
            Json variant = base;
            change(variant,patch);
            offered.push_back(std::move(patch));
            variant["id"] = std::to_string(offered.size());
            preview["shots"].list.push_back(std::move(variant));
        }
        Json result = execute(preview,job);
        result["remaining"] = config.budget;
        if (result.at("ok").str == "true")
            choices = std::move(offered);
        return result;
    }

    explicit Session(Job options) : config(std::move(options)) {}
    Json call(const Json& args) {
        if (args.has("try"))
            return audition(args);
        if (args.has("pick")) {
            args.only("selection", {"pick","action","only","range","draft"});
            if (choices.empty())
                throw runtime_error("Use try first. A new edit clears previous choices");
            Json next = args;
            next.fields.erase("pick");
            next["edit"] = choices[args.at("pick").integer("pick",1,int(choices.size()))-1];
            return call(next);
        }
        if (args.has("meter")) {
            args.only("request", {"meter"});
            return meter(args.at("meter"), config.root);
        }
        bool batch = args.has("batch");
        if (batch)
            args.only("request", {"action", "project", "batch", "only", "draft", "range"});
        else
            args.only("request", {"action", "project", "edit", "add", "drop", "order", "only", "draft", "range"});
        Job job = config;
        job.mode = args.get("action", "plan");
        if (job.mode != "plan" && job.mode != "preview" && job.mode != "film" && job.mode != "scout" &&
            job.mode != "save" && job.mode != "show" && job.mode != "undo" && job.mode != "compare")
            throw runtime_error("Unknown film action");
        if (job.mode == "compare") {
            args.only("comparison", {"action", "project", "edit"});
            if (!args.has("edit"))
                throw runtime_error("Use compare with a single shot edit");
        }
        bool update = batch || args.has("add") || args.has("drop") || args.has("project") ||
                      args.has("edit") || args.has("order");
        if ((job.mode == "undo" || job.mode == "show") && args.fields.size() != 1)
            throw runtime_error("Use show and undo on their own");
        bool undo = job.mode == "undo";
        Json next = undo ? backup : args.has("project") ? loadProject(args.at("project"), job.root) : project;
        if (next.type == Json::Null && !args.has("add") && !batch)
            throw runtime_error(undo ? "No previous shot edit" : "Supply project first");
        Json baseline;
        if (job.mode == "compare" && args.has("project"))
            baseline = next;
        if (batch) {
            const auto& group = args.at("batch");
            if (group.type != Json::List || group.list.empty() || group.list.size() > 32)
                throw runtime_error("Batch requires 1 to 32 changes");
            for (const auto& op : group.list) {
                op.only("batch", {"add","edit","order","drop"});
                if (op.fields.empty())
                    throw runtime_error("Expected a shot change");
                mutate(next, op, job);
            }
        } else
            mutate(next, args, job);
        if (job.mode == "show") {
            Json out = Json::object();
            out["ok"] = true;
            out["project"] = next;
            return out;
        }
        if (undo)
            job.mode = "plan";
        bool persist = job.mode == "save";
        if (persist)
            job.mode = "plan";
        if (job.mode != "film")
            job.audio.clear();
        job.only = args.get("only", job.only);
        job.draft = flag(args, "draft");
        if (args.has("range")) {
            auto& range = args.at("range");
            if (range.type != Json::List || range.list.size() != 2)
                throw runtime_error("Use range [begin,end]");
            job.begin = range.list[0].integer("begin", 0, 216000);
            job.end = range.list[1].integer("end", 1, 216000);
        }
        job.bounded = job.mode == "preview" || job.mode == "compare" || job.mode == "film";
        job.charge = [this](U64 n) { config.budget -= n; };
        Json result = execute(next, job);
        result["remaining"] = config.budget;
        if (result.at("ok").str != "true")
            return result;
        if (persist)
            result["file"] = saveProject(next, job.root);
        if (update || undo) {
            choices.clear();
            backup = std::move(project);
            if (job.mode == "compare" && args.has("project"))
                backup = std::move(baseline);
            project = std::move(next);
            if (undo)
                backup = Json();
        }
        return result;
    }
    Json safeCall(const Json& a) {
        try {
            return call(a);
        } catch (const std::exception& e) {
            Json result = fail(e.what());
            result["remaining"] = config.budget;
            return result;
        }
    }

    Json rpc(const Json& request) {
        Json response = Json::object();
        response["jsonrpc"] = "2.0";
        response["id"] = Json();
        auto error = [&](int code, const string& message) {
            auto e = Json::object();
            e["code"] = code;
            e["message"] = message;
            response["error"] = std::move(e);
            return response;
        };
        if (request.type != Json::Object || !request.has("jsonrpc") ||
            request.at("jsonrpc").type != Json::Text || request.at("jsonrpc").str != "2.0" ||
            !request.has("method") || request.at("method").type != Json::Text)
            return error(-32600, "Invalid request");
        const auto method = request.at("method").str;
        if (!request.has("id")) {
            if (state == 1 && method == "notifications/initialized")
                state = 2;
            return Json();
        }
        const auto& id = request.at("id");
        if (id.type != Json::Text && id.type != Json::Number)
            return error(-32600, "Invalid id");
        response["id"] = id;

        Json result = Json::object();
        auto params = request.has("params") ? request.at("params") : Json::object();
        if (params.type != Json::Object)
            return error(-32602, "Expected named parameters");
        if (method == "initialize") {
            if (state)
                return error(-32600, "Already initialized");
            if (!params.has("protocolVersion") || params.at("protocolVersion").type != Json::Text)
                return error(-32602, "Supply protocolVersion");
            auto version = params.at("protocolVersion").str;
            if (version != "2025-03-26" && version != "2025-06-18")
                version = "2025-11-25";
            result["protocolVersion"] = version;
            result["serverInfo"] = Json::parse(R"({"name":"forge","version":"0.2.0"})");
            result["capabilities"] = Json::parse(R"({"tools":{}})");
            state = 1;
        } else if (method == "ping") {
            // An empty result acknowledges a ping in any state.
        } else if (state != 2)
            return error(-32002, "Initialize first");
        else if (method == "tools/list") {
            result["tools"] = Json::array();
            result["tools"].list.push_back(agentSchema());
        } else if (method == "tools/call") {
            if (!params.has("name") || params.at("name").type != Json::Text ||
                params.at("name").str != "forge_film")
                return error(-32602, "Unknown tool");
            Json input = params.has("arguments") ? params.at("arguments") : Json::object();
            thumbnail.clear();
            config.inlineSheet = &thumbnail;
            Json answer = safeCall(input);
            if (!thumbnail.empty() && answer.has("file"))
                answer["inline_bytes"] = U64(thumbnail.size());
            Json text = Json::object();
            text["type"] = "text";
            text["text"] = answer.dump();
            result["isError"] = answer.at("ok").str != "true";
            result["content"] = Json::array();
            result["content"].list.push_back(std::move(text));
            const bool image = input.has("try") || (input.has("action") &&
                              (input.at("action").str == "preview" || input.at("action").str == "compare"));
            if (image && answer.has("file") && answer.has("bytes")) {
                Json img = Json::object();
                img["type"] = "image";
                img["mimeType"] = "image/png";
                if (thumbnail.empty()) {
                    std::ifstream file(localAsset(config.root, answer.at("file").str), std::ios::binary);
                    img["data"] = imageData(file);
                } else {
                    std::istringstream file(thumbnail, std::ios::binary);
                    img["data"] = imageData(file);
                }
                result["content"].list.push_back(std::move(img));
            }
        } else
            return error(-32601, "Unknown method");
        response["result"] = std::move(result);
        return response;
    }
};
} // namespace

Json agentSchema() { return Json::parse(tool); }

int stdioServer(const Job& config) {
    const bool rpc = config.mode == "mcp";
    Session session(config);
    string line;
    while (std::cin.good()) {
        line.clear();
        bool tooLong = false;
        for (char c; std::cin.get(c) && c != '\n';) {
            if (line.size() < 1048576u)
                line += c;
            else
                tooLong = true;
        }
        if (line.empty() || line == "\r")
            continue;
        Json response;
        try {
            if (tooLong)
                throw runtime_error("Request exceeds 1 MiB");
            Json input = Json::parse(line);
            response = rpc ? session.rpc(input) : session.safeCall(input);
        } catch (const std::exception& e) {
            response =
                rpc ? Json::parse(
                          R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"Invalid JSON"}})")
                    : fail(e.what());
        }
        if (response.type != Json::Null)
            std::cout << response.dump() << '\n' << std::flush;
        if (!std::cout)
            return 1;
    }
    return std::cin.bad() ? 1 : 0;
}
} // namespace forge::film
