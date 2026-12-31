#include "model/model.hpp"
#include <cstdlib>
#include <iostream>
#include <lua.hpp>
int main(int argc, char **argv) {
  if (argc != 3)
    return 1;
  setenv("FINPUT_DATA", argv[1], 1);
  setenv("MODEL_LIBRARY", argv[2], 1);
  finput::model::start(argv[1], true);
  auto L = luaL_newstate();
  luaL_openlibs(L);
  int err = luaL_dostring(L, R"(
 local function load(lang)
   return assert(package.loadlib(os.getenv("MODEL_LIBRARY"), "luaopen_finput_"..lang.."_lm"))()
 end
 local zh,ja=load("zh"),load("ja")
 assert(not zh.ready() and not zh.rerank_ready() and not ja.ready())
 assert(ja.lattice_ready(), "FJA1 not ready")
 assert(zh.index_has("nihao"))
 assert(zh.index_exact("nihao","ni hao")[2]=="你好")
 assert(not zh.index_has("xxxx"))
 local cost,text=ja.sentence_spans("にほんご")
 assert(text=="日本語", tostring(text))
 )");
  if (err)
    std::cerr << lua_tostring(L, -1) << '\n';
  lua_close(L);
  finput::model::stop();
  return err != 0;
}
