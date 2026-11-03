#include "test_common.hpp"
#include "Redactor/LlmService.hpp"
#include "Redactor/SearchView.hpp"
#include "TextEngine/Editor.hpp"
#include "cJSON.h"
#include <cassert>
#include <string>
#include <cstdio>
#include <filesystem>
#include <atomic>
#include <fstream>
#include <thread>

void test_llm_service()
{
  // 1. Test FIM prompt formatting
  std::string prefix = "def add(a, b):\n";
  std::string suffix = "\n    return a + b";

  std::string qwen_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "qwen2.5-coder:1.5b");
  assert(qwen_prompt == "<|fim_prefix|>def add(a, b):\n<|fim_suffix|>\n    return a + b<|fim_middle|>");

  std::string ds_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "deepseek-coder:1.3b");
  assert(ds_prompt == "<｜fim begin｜>def add(a, b):\n<｜fim hole｜>\n    return a + b<｜fim end｜>");

  std::string codestral_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "codestral-latest");
  assert(codestral_prompt == "[PREFIX]def add(a, b):\n[SUFFIX]\n    return a + b[MIDDLE]");

  std::string generic_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "starcoder2:3b");
  assert(generic_prompt == "<fim_prefix>def add(a, b):\n<fim_suffix>\n    return a + b<fim_middle>");

  // 2. Test Request Body Building (Ollama FIM)
  LlmConfig ollama_cfg;
  ollama_cfg.enabled = true;
  ollama_cfg.provider = "ollama";
  ollama_cfg.endpoint = "http://localhost:11434/api/generate";
  ollama_cfg.model = "qwen2.5-coder:1.5b";
  ollama_cfg.max_tokens = 64;
  ollama_cfg.temperature = 0.2f;

  LlmRequest fim_req{
    .id = 1,
    .kind = LlmRequestKind::COMPLETION,
    .prefix = prefix,
    .suffix = suffix,
    .filename = "test.py"
  };

  std::string ollama_body = LlmService::BuildRequestBody(ollama_cfg, fim_req);
  cJSON *o_json = cJSON_Parse(ollama_body.c_str());
  assert(o_json != nullptr);
  assert(std::string(cJSON_GetObjectItem(o_json, "model")->valuestring) == "qwen2.5-coder:1.5b");
  assert(std::string(cJSON_GetObjectItem(o_json, "prompt")->valuestring) == qwen_prompt);
  assert(cJSON_GetObjectItem(o_json, "stream")->valueint == 0); // false
  cJSON *options = cJSON_GetObjectItem(o_json, "options");
  assert(options != nullptr);
  assert(cJSON_GetObjectItem(options, "num_predict")->valueint == 64);
  cJSON_Delete(o_json);

  // 3. Test Request Body Building (Instruction Edit Mode)
  LlmConfig openai_cfg;
  openai_cfg.enabled = true;
  openai_cfg.provider = "openai";
  openai_cfg.endpoint = "https://api.openai.com/v1/chat/completions";
  openai_cfg.model = "gpt-4o-mini";
  openai_cfg.max_tokens = 128;
  openai_cfg.temperature = 0.1f;

  LlmRequest edit_req{
    .id = 2,
    .kind = LlmRequestKind::INSTRUCTION_EDIT,
    .prefix = "int old_func() { return -1; }",
    .instruction = "Refactor old_func to return 42",
    .filename = "main.cpp",
    .language = "cpp"
  };

  std::string openai_edit_body = LlmService::BuildRequestBody(openai_cfg, edit_req);
  cJSON *oa_json = cJSON_Parse(openai_edit_body.c_str());
  assert(oa_json != nullptr);
  assert(std::string(cJSON_GetObjectItem(oa_json, "model")->valuestring) == "gpt-4o-mini");
  cJSON *messages = cJSON_GetObjectItem(oa_json, "messages");
  assert(messages && cJSON_GetArraySize(messages) == 2);
  cJSON_Delete(oa_json);

  // 4. Test Response Parsing & Fence Stripping
  std::string raw_ollama_resp = "{\"model\":\"qwen2.5-coder\",\"response\":\"    return a + b\",\"done\":true}";
  std::string parsed_ollama = LlmService::ParseCompletionResponse("ollama", raw_ollama_resp);
  assert(parsed_ollama == "    return a + b");

  std::string raw_fenced_resp = "{\"choices\":[{\"message\":{\"content\":\"```cpp\\nint old_func() { return 42; }\\n```\"}}]}";
  std::string parsed_fenced = LlmService::ParseCompletionResponse("openai", raw_fenced_resp);
  assert(parsed_fenced == "int old_func() { return 42; }\n");

  std::string raw_anthropic_resp = "{\"content\":[{\"type\":\"text\",\"text\":\"int old_func() { return 42; }\"}]}";
  std::string parsed_anthropic = LlmService::ParseCompletionResponse("anthropic", raw_anthropic_resp);
  assert(parsed_anthropic == "int old_func() { return 42; }");

  // 5. Test LlmService Lifecycle & Queue
  LlmService service;
  assert(service.RequestCompletion("prefix", "suffix") == 0);

  service.Init(ollama_cfg);
  uint64_t id1 = service.RequestCompletion(prefix, suffix, "test.py");
  assert(id1 > 0);

  uint64_t id2 = service.RequestEdit("instruction", "code", "main.cpp");
  assert(id2 > id1);

  service.Stop();
  assert(service.RequestCompletion(prefix, suffix) == 0);
}
REGISTER_TEST(test_llm_service);

void test_llm_stream_chunk_parsing()
{
  // 1. Ollama ndjson chunk
  std::string delta1;
  bool done1 = false;
  std::string ollama_chunk = "{\"model\":\"qwen2.5-coder\",\"response\":\"hello \",\"done\":false}";
  bool res1 = LlmService::ParseStreamChunk("ollama", ollama_chunk, delta1, done1);
  assert(res1);
  assert(delta1 == "hello ");
  assert(!done1);

  // Ollama done chunk
  std::string delta1_done;
  bool done1_done = false;
  std::string ollama_done = "{\"model\":\"qwen2.5-coder\",\"response\":\"\",\"done\":true}";
  LlmService::ParseStreamChunk("ollama", ollama_done, delta1_done, done1_done);
  assert(done1_done);

  // 2. OpenAI SSE chunk
  std::string delta2;
  bool done2 = false;
  std::string openai_chunk = "data: {\"choices\":[{\"delta\":{\"content\":\"world\"}}]}";
  bool res2 = LlmService::ParseStreamChunk("openai", openai_chunk, delta2, done2);
  assert(res2);
  assert(delta2 == "world");
  assert(!done2);

  // OpenAI DONE marker
  std::string delta_done;
  bool is_done = false;
  LlmService::ParseStreamChunk("openai", "data: [DONE]", delta_done, is_done);
  assert(is_done);

  // 3. Anthropic content block delta
  std::string delta3;
  bool done3 = false;
  std::string anthropic_chunk = "{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"!\"}}";
  bool res3 = LlmService::ParseStreamChunk("anthropic", anthropic_chunk, delta3, done3);
  assert(res3);
  assert(delta3 == "!");
}
REGISTER_TEST(test_llm_stream_chunk_parsing);

static std::string MakeTempDbPath(const char *name)
{
  auto tmp = std::filesystem::temp_directory_path() / name;
  std::filesystem::remove(tmp);
  return tmp.string();
}

void test_bm25_context_retrieval()
{
  ContextRetriever retriever;
  std::string db = MakeTempDbPath("test_bm25.db");
  assert(retriever.InitFts(db));

  retriever.IndexFile("src/DockTree.cpp",
    "void DockTree::SplitHorizontal(Node *target, float ratio) {\n"
    "  target->type = SplitType::HORIZONTAL;\n"
    "  target->split_ratio = ratio;\n"
    "}\n");

  retriever.IndexFile("src/Math.cpp",
    "float CalculateVectorLength(float x, float y) {\n"
    "  return std::sqrt(x * x + y * y);\n"
    "}\n");

  retriever.IndexFile("src/Editor.cpp",
    "void Editor::InsertText(const std::string &text) {\n"
    "  buffer.Insert(cursor_a, text);\n"
    "}\n");

  // Query for DockTree horizontal split
  auto results = retriever.Query("DockTree SplitHorizontal ratio", 2);
  assert(!results.empty());
  assert(results[0].chunk.file_path == "src/DockTree.cpp");
  assert(results[0].score > 0.0);

  // Query for Math function
  auto math_results = retriever.Query("CalculateVectorLength sqrt", 1);
  assert(!math_results.empty());
  assert(math_results[0].chunk.file_path == "src/Math.cpp");

  // Format context prompt
  std::string prompt_ctx = retriever.FormatContextPrompt("DockTree SplitHorizontal", 1);
  assert(prompt_ctx.find("src/DockTree.cpp") != std::string::npos);
  assert(prompt_ctx.find("HORIZONTAL") != std::string::npos);

  retriever.CloseFts();
  std::filesystem::remove(db);
}
REGISTER_TEST(test_bm25_context_retrieval);

// Hidden and build directories are skipped with everything under them, not
// just their own entry.
void test_context_retriever_index_directory_skips_build_dirs()
{
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "test_retriever_skip_dirs";
  fs::remove_all(root);
  for (const char *dir : {"src", "build/gen", "node_modules/pkg", ".git/objects", "dist", "target"}) {
    fs::create_directories(root / dir);
  }
  const char *code = "int f() { return 1; }\n";
  for (const char *file : {"src/a.cpp", "top.cpp", "build/gen/b.cpp", "node_modules/pkg/c.js",
                           ".git/objects/d.cpp", "dist/e.js", "target/f.rs"}) {
    std::ofstream(root / file) << code;
  }

  ContextRetriever retriever;
  retriever.IndexDirectory(root.string());
  assert(retriever.GetIndexedFileCount() == 2);
  for (const auto &chunk : retriever.GetChunks()) {
    assert(chunk.file_path.find("src") != std::string::npos || chunk.file_path.find("top.cpp") != std::string::npos);
  }
  fs::remove_all(root);
}
REGISTER_TEST(test_context_retriever_index_directory_skips_build_dirs);

// LlmService::Init closes and the next one reopens the FTS database while a
// worker may still be indexing into it.
void test_context_retriever_fts_close_while_indexing()
{
  ContextRetriever retriever;
  std::string db = MakeTempDbPath("test_fts_close_race.db");
  assert(retriever.InitFts(db));
  std::atomic<bool> done{false};
  std::thread indexer([&] {
    for (int i = 0; i < 200; i++) {
      retriever.IndexFile("f" + std::to_string(i) + ".cpp", "int value_" + std::to_string(i) + " = 1;\n");
    }
    done = true;
  });
  while (!done) {
    retriever.CloseFts();
    retriever.InitFts(db);
  }
  indexer.join();
  assert(retriever.GetIndexedFileCount() == 200);
  retriever.CloseFts();
  std::filesystem::remove(db);
}
REGISTER_TEST(test_context_retriever_fts_close_while_indexing);

void test_vector_embeddings_and_semantic_retrieval()
{
  ContextRetriever retriever;
  std::string db = MakeTempDbPath("test_vector.db");
  assert(retriever.InitFts(db));
  // 1. Vector computation and Cosine Similarity
  auto vec_a = retriever.ComputeEmbedding("calculate vector length and euclidean distance");
  auto vec_b = retriever.ComputeEmbedding("calculate vector distance");
  auto vec_c = retriever.ComputeEmbedding("render user interface graphics buffer");

  assert(vec_a.size() == retriever.embedding_dim);
  assert(vec_b.size() == retriever.embedding_dim);
  assert(vec_c.size() == retriever.embedding_dim);

  // Direct hash fallback test
  auto hash_a = EmbeddingEngine::ComputeHashEmbedding("calculate vector length", 64);
  assert(hash_a.size() == 64);

  // Self similarity is 1.0
  float sim_self = ContextRetriever::CosineSimilarity(vec_a, vec_a);
  assert(std::abs(sim_self - 1.0f) < 1e-4f);

  // Related text has higher similarity than unrelated text
  float sim_ab = ContextRetriever::CosineSimilarity(vec_a, vec_b);
  float sim_ac = ContextRetriever::CosineSimilarity(vec_a, vec_c);
  assert(sim_ab > sim_ac);

  // 2. Semantic Indexing
  retriever.IndexFile("src/Auth.cpp",
    "bool VerifySessionToken(const std::string &token) {\n"
    "  return ValidateAuthBearer(token);\n"
    "}\n");

  retriever.IndexFile("src/Gfx.cpp",
    "void RenderPipelineDrawTriangles(Batch *batch) {\n"
    "  glDrawElements(GL_TRIANGLES, batch->count, GL_UNSIGNED_INT, 0);\n"
    "}\n");

  // Semantic query: "authentication and token validation"
  // Note: "authentication" and "validation" differ in exact words from "VerifySessionToken" and "ValidateAuthBearer"
  auto semantic_res = retriever.QuerySemantic("authenticate token session validation", 1);
  assert(!semantic_res.empty());
  assert(semantic_res[0].chunk.file_path == "src/Auth.cpp");
  assert(semantic_res[0].vector_score > 0.0);

  // 3. Hybrid search (BM25 + Semantic Cosine Similarity)
  auto hybrid_res = retriever.QueryHybrid("VerifySessionToken authenticate", 2, 0.5);
  assert(!hybrid_res.empty());
  assert(hybrid_res[0].chunk.file_path == "src/Auth.cpp");
  assert(hybrid_res[0].score > 0.0);
  assert(hybrid_res[0].bm25_score > 0.0);
  assert(hybrid_res[0].vector_score > 0.0);

  // 4. Custom Neural Embedding Injection
  std::vector<float> custom_vec(64, 0.0f);
  custom_vec[0] = 1.0f;
  assert(!retriever.GetChunks().empty());
  retriever.SetChunkEmbedding(0, custom_vec);

  std::vector<float> probe_vec(64, 0.0f);
  probe_vec[0] = 1.0f;
  auto vec_results = retriever.QueryVector(probe_vec, 1);
  assert(!vec_results.empty());
  assert(std::abs(vec_results[0].vector_score - 1.0f) < 1e-4f);

  retriever.CloseFts();
  std::filesystem::remove(db);
}
REGISTER_TEST(test_vector_embeddings_and_semantic_retrieval);

void test_semantic_search_view_and_workspace_indexing()
{
  ContextRetriever retriever;
  std::string db = MakeTempDbPath("test_workspace.db");
  assert(retriever.InitFts(db));

  // 1. Initial indexing of two files
  retriever.IndexFile("src/Database.cpp",
    "void ConnectPostgres(const std::string &conn_str) {\n"
    "  PGconn *conn = PQconnectdb(conn_str.c_str());\n"
    "}\n");

  retriever.IndexFile("src/Router.cpp",
    "void RegisterHttpRoute(const std::string &path, Handler h) {\n"
    "  routes[path] = h;\n"
    "}\n");

  assert(retriever.GetIndexedFileCount() == 2);
  size_t initial_chunks = retriever.GetChunkCount();
  assert(initial_chunks >= 2);

  // 2. Incremental re-indexing (e.g. on file save) replaces chunks without bloating
  retriever.IndexFile("src/Database.cpp",
    "void ConnectPostgresPool(const std::string &conn_str, int max_conns) {\n"
    "  InitPool(conn_str, max_conns);\n"
    "}\n");

  assert(retriever.GetIndexedFileCount() == 2);
  assert(retriever.GetChunkCount() == initial_chunks);

  // Verify content was updated
  auto updated_query = retriever.Query("ConnectPostgresPool InitPool", 1);
  assert(!updated_query.empty());
  assert(updated_query[0].chunk.content.find("ConnectPostgresPool") != std::string::npos);

  // 3. Test SearchView in SEMANTIC mode
  SearchView sv;
  sv.kind = SearchKind::SEMANTIC;
  sv.query_input.buf = "database connection pool postgres";

  sv.ExecuteSemantic(retriever);
  assert(!sv.results.empty());
  assert(sv.results[0].file == "src/Database.cpp");
  assert(sv.results[0].line == 1);
  assert(sv.results[0].text.find("%]") != std::string::npos);

  // 4. File Removal
  retriever.RemoveFile("src/Database.cpp");
  assert(retriever.GetIndexedFileCount() == 1);
  auto after_remove = retriever.Query("ConnectPostgresPool", 1);
  assert(after_remove.empty());

  retriever.CloseFts();
  std::filesystem::remove(db);
}
REGISTER_TEST(test_semantic_search_view_and_workspace_indexing);

void test_fts5_bm25_query()
{
  ContextRetriever retriever;
  std::string db = MakeTempDbPath("test_fts5_bm25.db");
  assert(retriever.InitFts(db));

  retriever.IndexFile("src/Parser.cpp",
    "Token Parser::ParseExpression(int precedence) {\n"
    "  Token left = ParsePrimary();\n"
    "  while (CurrentPrecedence() > precedence) {\n"
    "    left = ParseBinaryOp(left);\n"
    "  }\n"
    "  return left;\n"
    "}\n");

  retriever.IndexFile("src/Lexer.cpp",
    "void Lexer::Advance() {\n"
    "  current_char = source[++pos];\n"
    "}\n"
    "Token Lexer::NextToken() {\n"
    "  SkipWhitespace();\n"
    "  return ScanToken();\n"
    "}\n");

  // BM25 should rank Parser higher for expression parsing queries
  auto results = retriever.Query("ParseExpression precedence", 2);
  assert(!results.empty());
  assert(results[0].chunk.file_path == "src/Parser.cpp");
  assert(results[0].bm25_score > 0.0);

  // Both files mention Token, but Parser has more relevant terms
  auto token_results = retriever.Query("Token ParsePrimary", 2);
  assert(!token_results.empty());
  assert(token_results[0].chunk.file_path == "src/Parser.cpp");

  retriever.CloseFts();
  std::filesystem::remove(db);
}
REGISTER_TEST(test_fts5_bm25_query);

void test_fts5_incremental_reindex()
{
  ContextRetriever retriever;
  std::string db = MakeTempDbPath("test_fts5_reindex.db");
  assert(retriever.InitFts(db));

  retriever.IndexFile("src/Config.cpp",
    "void LoadConfig(const std::string &path) {\n"
    "  auto data = ReadFile(path);\n"
    "  ParseToml(data);\n"
    "}\n");

  auto old_results = retriever.Query("ParseToml ReadFile", 1);
  assert(!old_results.empty());
  assert(old_results[0].chunk.content.find("ParseToml") != std::string::npos);

  // Re-index with updated content
  retriever.IndexFile("src/Config.cpp",
    "void LoadConfig(const std::string &path) {\n"
    "  auto data = ReadFile(path);\n"
    "  ParseJson(data);\n"
    "}\n");

  // Old content should be gone
  auto toml_results = retriever.Query("ParseToml", 1);
  assert(toml_results.empty());

  // New content should be found
  auto json_results = retriever.Query("ParseJson ReadFile", 1);
  assert(!json_results.empty());
  assert(json_results[0].chunk.content.find("ParseJson") != std::string::npos);

  // Chunk count should not have grown
  assert(retriever.GetChunkCount() == 1);

  retriever.CloseFts();
  std::filesystem::remove(db);
}
REGISTER_TEST(test_fts5_incremental_reindex);

void test_fts5_remove_file()
{
  ContextRetriever retriever;
  std::string db = MakeTempDbPath("test_fts5_remove.db");
  assert(retriever.InitFts(db));

  retriever.IndexFile("src/Logger.cpp",
    "void Logger::LogError(const std::string &msg) {\n"
    "  WriteToFile(error_log, msg);\n"
    "}\n");

  auto before = retriever.Query("LogError WriteToFile", 1);
  assert(!before.empty());

  retriever.RemoveFile("src/Logger.cpp");

  auto after = retriever.Query("LogError WriteToFile", 1);
  assert(after.empty());
  assert(retriever.GetChunkCount() == 0);

  retriever.CloseFts();
  std::filesystem::remove(db);
}
REGISTER_TEST(test_fts5_remove_file);
