-- The one romaji table for kana. finput_japanese.lua loads it at run time and
-- tools/BuildJapaneseDictionary.cs reads it as data, so keep the format: one row
-- per line holding two quoted, equal-length word lists (romaji, then kana).
-- Input-only spellings live in finput_japanese.lua; they must not change these.
return {
  {"a i u e o", "あ い う え お"},
  {"ka ki ku ke ko ga gi gu ge go", "か き く け こ が ぎ ぐ げ ご"},
  {"sa shi su se so za ji zu ze zo", "さ し す せ そ ざ じ ず ぜ ぞ"},
  {"ta chi tsu te to da di du de do", "た ち つ て と だ ぢ づ で ど"},
  {"na ni nu ne no ha hi fu he ho", "な に ぬ ね の は ひ ふ へ ほ"},
  {"ba bi bu be bo pa pi pu pe po", "ば び ぶ べ ぼ ぱ ぴ ぷ ぺ ぽ"},
  {"ma mi mu me mo ya yu yo ra ri ru re ro", "ま み む め も や ゆ よ ら り る れ ろ"},
  {"wa wo vu wi we fa fi fe fo va vi ve vo", "わ を ゔ うぃ うぇ ふぁ ふぃ ふぇ ふぉ ゔぁ ゔぃ ゔぇ ゔぉ"},
  {"sha shu sho she cha chu cho che ja ju jo je", "しゃ しゅ しょ しぇ ちゃ ちゅ ちょ ちぇ じゃ じゅ じょ じぇ"},
  {"tsa tsi tse tso thi dhi twu dwu who", "つぁ つぃ つぇ つぉ てぃ でぃ とぅ どぅ うぉ"},
  {"kya kyu kyo gya gyu gyo nya nyu nyo hya hyu hyo bya byu byo pya pyu pyo mya myu myo rya ryu ryo dya dyu dyo", "きゃ きゅ きょ ぎゃ ぎゅ ぎょ にゃ にゅ にょ ひゃ ひゅ ひょ びゃ びゅ びょ ぴゃ ぴゅ ぴょ みゃ みゅ みょ りゃ りゅ りょ ぢゃ ぢゅ ぢょ"},
  {"xa xi xu xe xo xya xyu xyo xtsu -", "ぁ ぃ ぅ ぇ ぉ ゃ ゅ ょ っ ー"},
}
