/******************************************************************************
 *
 * Project:  Generic common data format
 * Purpose:  Reads a kerchunk reference file: where the chunks of the arrays of other files are
 * Author:   Maarten Plieger, plieger "at" knmi.nl
 * Date:     2026-12-14
 *
 ******************************************************************************
 *
 * Copyright 2026, Royal Netherlands Meteorological Institute (KNMI)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ******************************************************************************/

#include "KerchunkReferences.h"
#include "objectstore/ByteRangeReader.h"
#include "CDebugger.h"
#include "CTString.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace Kerchunk {

  static const char *const KERCHUNK_EXTENSION = ".kerchunk.json";
  static const char *const BASE64_PREFIX = "base64:";

  static std::string getEnvironment(const char *name) {
    const char *value = getenv(name);
    return value == nullptr ? "" : value;
  }

  bool Location::hasMode(const char *mode) const { return std::find(modes.begin(), modes.end(), mode) != modes.end(); }

  Location parseLocation(const std::string &location) {
    Location result;
    const auto hash = location.find('#');
    result.url = location.substr(0, hash);
    if (hash == std::string::npos) return result;
    result.hasFragment = true;
    for (const auto &parameter: CT::split(location.substr(hash + 1), "&")) {
      const auto equals = parameter.find('=');
      const std::string key = parameter.substr(0, equals);
      const std::string value = equals == std::string::npos ? "" : parameter.substr(equals + 1);
      result.parameters[key] = value;
      if (key == "mode") {
        for (const auto &mode: CT::split(value, ",")) result.modes.push_back(mode);
      }
    }
    return result;
  }

  bool isKerchunkLocation(const std::string &location) {
    const Location parsed = parseLocation(location);
    if (parsed.hasFragment) return parsed.hasMode("kerchunk");
    return CT::endsWith(CT::toLowerCase(parsed.url.substr(0, parsed.url.find('?'))), KERCHUNK_EXTENSION);
  }

  /* Puts NaN, Infinity and -Infinity outside strings between quotes. Python writes these in JSON, but they are not valid JSON. */
  static std::string quoteNonFiniteNumbers(const std::string &text) {
    std::string result;
    result.reserve(text.size() + 16);
    bool inString = false;
    for (size_t position = 0; position < text.size(); position++) {
      const char c = text[position];
      if (inString) {
        result += c;
        if (c == '\\' && position + 1 < text.size()) {
          result += text[++position];
        } else if (c == '"') {
          inString = false;
        }
        continue;
      }
      if (c == '"') inString = true;
      bool replaced = false;
      if (c == 'N' || c == 'I' || c == '-') {
        for (const char *token: {"-Infinity", "Infinity", "NaN"}) {
          if (text.compare(position, strlen(token), token) == 0) {
            result += std::string("\"") + token + "\"";
            position += strlen(token) - 1;
            replaced = true;
            break;
          }
        }
      }
      if (!replaced) result += c;
    }
    return result;
  }

  template <typename Json> static bool parseJsonAs(const std::string &text, Json &result, const std::string &description) {
    try {
      result = Json::parse(text);
      return true;
    } catch (const std::exception &) {
    }
    try {
      result = Json::parse(quoteNonFiniteNumbers(text));
      return true;
    } catch (const std::exception &exception) {
      CDBError("Unable to parse [%s] as JSON: %s", description.c_str(), exception.what());
      return false;
    }
  }

  bool parseJson(const std::string &text, nlohmann::ordered_json &result, const std::string &description) { return parseJsonAs(text, result, description); }

  /* Percent-encodes everything except the unreserved characters and the slash */
  static std::string percentEncodePath(const std::string &path) {
    static const char *hex = "0123456789ABCDEF";
    std::string result;
    for (const unsigned char c: path) {
      if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
        result += (char)c;
      } else {
        result += '%';
        result += hex[c >> 4];
        result += hex[c & 15];
      }
    }
    return result;
  }

  /* https://host:port of a URL, without path; empty when it has no host */
  static std::string getOrigin(const std::string &url) {
    const auto schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) return "";
    const auto pathStart = url.find('/', schemeEnd + 3);
    const std::string origin = url.substr(0, pathStart);
    return origin.size() > schemeEnd + 3 ? origin : "";
  }

  static bool hasScheme(const std::string &url) {
    const auto schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos || schemeEnd == 0) return false;
    return std::all_of(url.begin(), url.begin() + schemeEnd, [](unsigned char c) { return isalnum(c) || c == '+' || c == '-' || c == '.'; });
  }

  /** What the files in a reference file are resolved against */
  struct Base {
    std::string url;        // Of the reference file: http(s) URL or path on disk
    bool isRemote = false;  // The reference file was read over HTTP(S)
    bool isS3 = false;      // ... from S3
    std::string directory;  // The directory or URL of the reference file, ending in a slash
    std::string s3Endpoint; // https://host[:port] that s3:// URLs are read from
    std::string s3Region;
    std::string problem; // Why the location cannot be read; empty when it can
  };

  static Base getBase(const std::string &location) {
    Base base;
    const Location parsed = parseLocation(location);
    base.s3Region = parsed.parameters.count("aws.region") ? parsed.parameters.at("aws.region") : "";
    if (base.s3Region.empty()) base.s3Region = getEnvironment("AWS_REGION");
    if (base.s3Region.empty()) base.s3Region = getEnvironment("AWS_DEFAULT_REGION");
    if (base.s3Region.empty()) base.s3Region = "us-east-1";

    base.url = parsed.url;
    if (ObjectStore::isHttpUrl(base.url) && parsed.hasMode("s3")) {
      // The reference file is on S3: its endpoint is where s3:// URLs in it are read from
      base.s3Endpoint = getOrigin(base.url);
      base.isS3 = true;
    }
    if (base.s3Endpoint.empty()) base.s3Endpoint = getEnvironment("AWS_ENDPOINT_URL_S3");
    if (base.s3Endpoint.empty()) base.s3Endpoint = getEnvironment("AWS_ENDPOINT_URL");
    if (base.s3Endpoint.empty()) base.s3Endpoint = "https://s3." + base.s3Region + ".amazonaws.com";
    while (CT::endsWith(base.s3Endpoint, "/")) base.s3Endpoint.pop_back();

    if (CT::startsWith(base.url, "s3://")) {
      const std::string bucketAndKey = base.url.substr(5);
      if (bucketAndKey.empty() || bucketAndKey[0] == '/' || bucketAndKey.find('/') == std::string::npos) {
        base.problem = "expected s3://<bucket>/<key>";
        return base;
      }
      base.url = base.s3Endpoint + "/" + percentEncodePath(bucketAndKey);
      base.isS3 = true;
    } else if (CT::startsWith(base.url, "file://")) {
      base.url = base.url.substr(7);
    } else if (hasScheme(base.url) && !ObjectStore::isHttpUrl(base.url)) {
      base.problem = "only http, https, s3 and file locations are supported";
      return base;
    }
    base.isRemote = ObjectStore::isHttpUrl(base.url);
    // Without the query string of a URL
    const std::string path = base.isRemote ? base.url.substr(0, base.url.find('?')) : base.url;
    const auto slash = path.rfind('/');
    base.directory = slash == std::string::npos ? "" : path.substr(0, slash + 1);
    return base;
  }

  /* The file a reference points to. Returns the problem, or empty. */
  static std::string resolveTarget(const std::string &target, const Base &base, ReferencedFile &file) {
    file = ReferencedFile();
    if (target.empty()) return "the reference has an empty file name";
    if (CT::startsWith(target, "s3://")) {
      const std::string bucketAndKey = target.substr(5);
      if (bucketAndKey.empty() || bucketAndKey[0] == '/') return "expected s3://<bucket>/<key>";
      file.url = base.s3Endpoint + "/" + percentEncodePath(bucketAndKey);
      file.s3Region = base.s3Region;
      return "";
    }
    if (ObjectStore::isHttpUrl(target)) {
      file.url = target;
      // Only requests to the S3 endpoint are signed
      if (CT::startsWith(target, base.s3Endpoint + "/")) file.s3Region = base.s3Region;
      return "";
    }
    const bool isFileUrl = CT::startsWith(target, "file://");
    if (hasScheme(target) && !isFileUrl) return "only http, https, s3 and file URLs are supported";
    const std::string path = isFileUrl ? target.substr(7) : target;
    if (isFileUrl || path[0] == '/') {
      // What is published on a web server or in a bucket does not get to read the disk of this server
      if (base.isRemote) return "a reference file that is read over the network cannot refer to a file on disk";
      file.url = path;
      return "";
    }
    // Relative to the reference file
    file.url = base.directory + (base.isRemote ? percentEncodePath(path) : path);
    if (base.isS3) file.s3Region = base.s3Region;
    return "";
  }

  static bool isMetadataKey(const std::string &key) {
    const auto slash = key.rfind('/');
    const std::string name = slash == std::string::npos ? key : key.substr(slash + 1);
    return name == ".zarray" || name == ".zattrs" || name == ".zgroup" || name == ".zmetadata";
  }

  /* Fills in the templates of a version 1 reference file, like {{u}}/file.nc. Returns false when a template is not known. */
  static bool fillTemplates(std::string &url, const std::map<std::string, std::string> &templates) {
    size_t position = 0;
    while ((position = url.find("{{", position)) != std::string::npos) {
      const auto end = url.find("}}", position);
      if (end == std::string::npos) return false;
      const std::string name = CT::trim(url.substr(position + 2, end - position - 2));
      const auto found = templates.find(name);
      if (found == templates.end()) return false;
      url.replace(position, end + 2 - position, found->second);
      position += found->second.size();
    }
    return true;
  }

  int parseReferences(std::string &text, const std::string &location, References &references) {
    references = References();
    references.location = location;
    const Base base = getBase(location);
    if (!base.problem.empty()) {
      CDBError("Unable to read kerchunk references [%s]: %s", location.c_str(), base.problem.c_str());
      return 1;
    }

    // Keys in any order: a reference file can have a reference for every chunk of many files
    nlohmann::json document;
    if (!parseJsonAs(text, document, location)) return 1;
    text = std::string();
    if (!document.is_object()) {
      CDBError("[%s] is not a kerchunk reference file: it is not a JSON object", location.c_str());
      return 1;
    }
    std::map<std::string, std::string> templates;
    nlohmann::json *refs = &document;
    const auto version1 = document.find("refs");
    if (version1 != document.end() && version1->is_object()) {
      refs = &*version1;
      const auto gen = document.find("gen");
      if (gen != document.end() && !gen->empty()) {
        CDBError("Unable to read kerchunk references [%s]: generated references (gen) are not supported", location.c_str());
        return 1;
      }
      const auto found = document.find("templates");
      if (found != document.end() && found->is_object()) {
        for (const auto &item: found->items()) {
          if (item.value().is_string()) templates[item.key()] = item.value().get<std::string>();
        }
      }
    }
    bool hasZarrMetadata = false;
    for (const auto &item: refs->items()) {
      if (isMetadataKey(item.key())) {
        hasZarrMetadata = true;
        break;
      }
    }
    if (!hasZarrMetadata) {
      CDBError("[%s] is not a kerchunk reference file: it has no .zgroup, .zarray or .zattrs", location.c_str());
      return 1;
    }

    std::unordered_map<std::string, uint32_t> fileIndices;
    for (auto &item: refs->items()) {
      const std::string &key = item.key();
      nlohmann::json &value = item.value();
      const bool isMetadata = isMetadataKey(key);

      if (value.is_array()) {
        // [file] or [file, offset, length]
        const bool valid = (value.size() == 1 || value.size() == 3) && (value[0].is_string() || value[0].is_null()) &&
                           (value.size() == 1 || (value[1].is_number_unsigned() && value[2].is_number_unsigned()));
        if (!valid || isMetadata) {
          CDBError("Unable to read kerchunk references [%s]: reference [%s] is %s", location.c_str(), key.c_str(),
                   isMetadata ? "metadata, which is only supported in the reference file itself" : "not [file] or [file, offset, length]");
          return 1;
        }
        if (value[0].is_null()) {
          CDBError("Unable to read kerchunk references [%s]: reference [%s] does not name a file", location.c_str(), key.c_str());
          return 1;
        }
        std::string target = value[0].get<std::string>();
        if (target.find("{{") != std::string::npos && !fillTemplates(target, templates)) {
          CDBError("Unable to read kerchunk references [%s]: reference [%s] uses a template that is not supported: %s", location.c_str(), key.c_str(), target.c_str());
          return 1;
        }
        auto found = fileIndices.find(target);
        if (found == fileIndices.end()) {
          ReferencedFile file;
          const std::string problem = resolveTarget(target, base, file);
          if (!problem.empty()) {
            CDBError("Unable to read kerchunk references [%s]: reference [%s] to [%s]: %s", location.c_str(), key.c_str(), target.c_str(), problem.c_str());
            return 1;
          }
          found = fileIndices.emplace(target, (uint32_t)references.files.size()).first;
          references.files.push_back(file);
        }
        ChunkReference chunk;
        chunk.file = found->second;
        if (value.size() == 3) {
          chunk.offset = value[1].get<uint64_t>();
          chunk.length = value[2].get<uint64_t>();
          // A chunk without bytes is written as inline data here, because length 0 stands for the whole file
          if (chunk.length == 0) {
            references.inlineChunks[key] = "";
            continue;
          }
        }
        references.chunks[key] = chunk;
        continue;
      }

      if (value.is_string()) {
        std::string &data = value.get_ref<std::string &>();
        if (CT::startsWith(data, BASE64_PREFIX)) {
          std::string decoded;
          if (!CT::decodeBase64(std::string_view(data).substr(strlen(BASE64_PREFIX)), decoded)) {
            CDBError("Unable to read kerchunk references [%s]: [%s] is not valid base64", location.c_str(), key.c_str());
            return 1;
          }
          data.swap(decoded);
        }
        if (isMetadata) {
          nlohmann::ordered_json parsed;
          if (!parseJson(data, parsed, location + " " + key)) return 1;
          references.metadata[key] = std::move(parsed);
        } else {
          references.inlineChunks[key] = std::move(data);
        }
        continue;
      }

      if (value.is_object() && isMetadata) {
        // Metadata that is written as JSON and not as the text of JSON. The order of the attributes is lost.
        references.metadata[key] = nlohmann::ordered_json::parse(value.dump());
        continue;
      }
      CDBError("Unable to read kerchunk references [%s]: [%s] is not a reference, text or metadata", location.c_str(), key.c_str());
      return 1;
    }
    return 0;
  }

  int readReferences(const std::string &location, References &references) {
    const Base base = getBase(location);
    if (!base.problem.empty()) {
      CDBError("Unable to read kerchunk references [%s]: %s", location.c_str(), base.problem.c_str());
      return 1;
    }
    ObjectStore::ByteRange range;
    range.url = base.url;
    if (base.isS3) range.s3Region = base.s3Region;
    std::string text;
    if (ObjectStore::readByteRanges({range}, [&text](size_t, std::string &data) { text.swap(data); }) != 0) {
      CDBError("Unable to read kerchunk references [%s]", location.c_str());
      return 1;
    }
    return parseReferences(text, location, references);
  }

} // namespace Kerchunk
