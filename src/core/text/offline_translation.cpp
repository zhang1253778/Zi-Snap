#include "offline_translation.h"

#include "config/app_logger.h"
#include "idle_release_scheduler.h"
#include "model_manager.h"
#include "offline_model_downloader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QLibrary>

#include <cstdlib>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>

#ifdef Q_OS_WIN
#include <objbase.h>
#endif

namespace OfflineTranslation {

namespace {

const auto kMozillaCdnBase = QStringLiteral("https://firefox-settings-attachments.cdn.mozilla.net/main-workspace/translations-models/");
const auto kGcsBase = QStringLiteral("https://storage.googleapis.com/moz-fx-translations-data--303e-prod-translations-data/");
const auto kBergamotNupkgUrl = QStringLiteral(
    "https://api.nuget.org/v3-flatcontainer/bergamottranslatorsharp/0.5.1/bergamottranslatorsharp.0.5.1.nupkg");
const auto kConfigFileName = QStringLiteral("config.intgemm8bitalpha.yml");

struct CdnFileSpec
{
    QString fileName;
    QString location;
    QString sha256;
    qint64 sizeBytes = 0;
};

struct PairAssetSpec
{
    QString pairId;
    QList<CdnFileSpec> cdnFiles;
    QStringList gcsFiles;
};

struct PackAssetSpec
{
    OfflineTranslationPackInfo info;
    QList<PairAssetSpec> pairs;
};

QString pairDirectionLabel(const QString& pairId)
{
    static const QHash<QString, QString> labels{
        {QStringLiteral("zh-en"), QStringLiteral("中→英")},
        {QStringLiteral("en-zh"), QStringLiteral("英→中")},
        {QStringLiteral("zh_hant-en"), QStringLiteral("繁→英")},
        {QStringLiteral("en-zh_hant"), QStringLiteral("英→繁")},
        {QStringLiteral("ja-en"), QStringLiteral("日→英")},
        {QStringLiteral("en-ja"), QStringLiteral("英→日")},
        {QStringLiteral("ko-en"), QStringLiteral("韩→英")},
        {QStringLiteral("en-ko"), QStringLiteral("英→韩")},
        {QStringLiteral("ru-en"), QStringLiteral("俄→英")},
        {QStringLiteral("en-ru"), QStringLiteral("英→俄")},
        {QStringLiteral("fr-en"), QStringLiteral("法→英")},
        {QStringLiteral("en-fr"), QStringLiteral("英→法")},
        {QStringLiteral("es-en"), QStringLiteral("西→英")},
        {QStringLiteral("en-es"), QStringLiteral("英→西")},
        {QStringLiteral("de-en"), QStringLiteral("德→英")},
        {QStringLiteral("en-de"), QStringLiteral("英→德")},
    };
    return labels.value(pairId, pairId);
}

QStringList gcsShared(const QString& dir, const QString& stem)
{
    return {
        dir + QStringLiteral("/model.") + stem + QStringLiteral(".intgemm.alphas.bin.gz"),
        dir + QStringLiteral("/lex.50.50.") + stem + QStringLiteral(".s2t.bin.gz"),
        dir + QStringLiteral("/vocab.") + stem + QStringLiteral(".spm.gz"),
    };
}

QStringList gcsSplit(const QString& dir, const QString& stem)
{
    return {
        dir + QStringLiteral("/model.") + stem + QStringLiteral(".intgemm.alphas.bin.gz"),
        dir + QStringLiteral("/lex.50.50.") + stem + QStringLiteral(".s2t.bin.gz"),
        dir + QStringLiteral("/srcvocab.") + stem + QStringLiteral(".spm.gz"),
        dir + QStringLiteral("/trgvocab.") + stem + QStringLiteral(".spm.gz"),
    };
}

const QList<PackAssetSpec>& allSpecs()
{
    static const QList<PackAssetSpec> specs{
        {{QStringLiteral("zh-en"), QStringLiteral("中英互译"), QStringLiteral("约 100MB"),
          {QStringLiteral("zh-en"), QStringLiteral("en-zh")}},
         {{QStringLiteral("zh-en"),
           {{QStringLiteral("model.zhen.intgemm.alphas.bin"), QStringLiteral("715efbde-c974-4696-981a-83c0c5f82ad5.bin"),
             QStringLiteral("5cd149601802fc8a18124a1c1306144dbbedc058630c4ddb2d53aa76fa9c7c06"), 43977787},
            {QStringLiteral("lex.50.50.zhen.s2t.bin"), QStringLiteral("ae5f53d2-59ec-4aad-944d-999e50d6a65c.bin"),
             QStringLiteral("8524dd4c93ffd7f0ae7be32f77a7c14fea7cdbbebe34ea6ad0ec368d5ddd8b13"), 9219192},
            {QStringLiteral("vocab.zhen.spm"), QStringLiteral("17ff5d42-6d4c-42f8-ad3c-b8042b5bafa7.spm"),
             QStringLiteral("dff594318ab7d8b7b60b844ab98ebe6b932ae8045fab15235404c787715965b3"), 1359697}},
           gcsShared(QStringLiteral("models/zh-en/cjk_icu_base_LQeOIbF7Sbq3XA8lsRPotw/exported"), QStringLiteral("zhen"))},
          {QStringLiteral("en-zh"),
           {{QStringLiteral("model.enzh.intgemm.alphas.bin"), QStringLiteral("a7ff7d5e-e67e-406c-a34b-a7edea35b10e.bin"),
             QStringLiteral("4e5accc141373565ddc8fa1565bceaa8d0c3482a82cab8131c719ebcc6c2157c"), 43849787},
            {QStringLiteral("lex.50.50.enzh.s2t.bin"), QStringLiteral("da8fccc0-31df-4665-9703-96d36606e019.bin"),
             QStringLiteral("4a5e5827788060f1d718a8132b69440929387514a045796e9b77f935db68c055"), 6506248},
            {QStringLiteral("srcvocab.enzh.spm"), QStringLiteral("ea98c52c-58dc-45d5-af23-38f2b029d020.spm"),
             QStringLiteral("bd9b65504acc6d9726dd281f7defc2adb7c2c22d0688fe2f84697de25197c8c5"), 806952},
            {QStringLiteral("trgvocab.enzh.spm"), QStringLiteral("bddbda68-d4d2-4317-a0a1-119caa47525e.spm"),
             QStringLiteral("aded6993c36e440284d11cec3f6b8aef9c0e43188a772d80be342a713adf223d"), 772004}},
           gcsSplit(QStringLiteral("models/en-zh/llmaat_finetune10M_qe8_f2_ByQcSxGXQRqGi-UTxYE43g/exported"), QStringLiteral("enzh"))}}},
        {{QStringLiteral("zh-Hant"), QStringLiteral("繁英互译"), QStringLiteral("约 97MB"),
          {QStringLiteral("zh_hant-en"), QStringLiteral("en-zh_hant")}},
         {{QStringLiteral("zh_hant-en"),
           {{QStringLiteral("model.zhen.intgemm.alphas.bin"),
             QStringLiteral("20260522194230--6ca6db97-6bce-4110-981f-350e15965675--8323efd2-43e9-4886-9f60-35870d1744ea.bin"),
             QStringLiteral("0aee91790894458f5d367551f6edcd4c9cb97852c34f221bcbf9f4701ebcf0cd"), 43849787},
            {QStringLiteral("lex.50.50.zhen.s2t.bin"),
             QStringLiteral("20260522194215--6c386193-432a-422f-be5f-3cad0977e52b--a52e4a54-5f80-43ce-b873-1bc792ec1483.bin"),
             QStringLiteral("aa7daf6cfc85c0cd2c10e2944d66f6da55497c9c6408789f3adfded4074c2fb1"), 6385944},
            {QStringLiteral("srcvocab.zhen.spm"),
             QStringLiteral("20260522194213--ad6a9ed2-06ed-4c72-b6ba-aa4492bd582f--72fab356-41da-4bd6-a22c-aa5456ba3ea1.spm"),
             QStringLiteral("5cc6a76611dbf86219f109141533606b15ecb34eee83673bb86b2c16b14734db"), 769669},
            {QStringLiteral("trgvocab.zhen.spm"),
             QStringLiteral("20260522194217--5e1d7df1-80a8-4142-ae9d-0ff51b8c2fbc--5e39a274-9805-4d87-a950-39b3d95aac93.spm"),
             QStringLiteral("7bf002db37c10d3b114cc5588d7fdcb16c57d0fd1e2c34354c22cc9f0b6c3c29"), 812572}},
           gcsSplit(QStringLiteral("models/zh_hant-en/zh_hant_openlid_zh_tw_lr0002_WJi5Ozi7SZWC6hgfD5GhTA/exported"), QStringLiteral("zh_hanten"))},
          {QStringLiteral("en-zh_hant"),
           {{QStringLiteral("model.enzh.intgemm.alphas.bin"),
             QStringLiteral("20260522194155--76d2a34e-7ef2-4829-ac1a-a1319b852dc5--72be7771-db83-4218-bec5-44f021cbf00b.bin"),
             QStringLiteral("559ab90d723a58c1f1e2ab7cc12137bc667af5ba3e325e3eb30b5cdc930db520"), 43849787},
            {QStringLiteral("lex.50.50.enzh.s2t.bin"),
             QStringLiteral("20260522194159--13a8d548-8d6a-46f6-ab8d-ea19098b7fe8--6cf4bdcb-dbe5-4e2d-af40-a02b440fdcc9.bin"),
             QStringLiteral("d891404d1436a7334df12539fe30a26f9e9f2b80bd42fdb8b5f8849e8a1e942b"), 4057188},
            {QStringLiteral("srcvocab.enzh.spm"),
             QStringLiteral("20260522194144--b93467f8-2c0b-43f4-a662-19cae5c7f899--ae44a945-6ed0-44d2-88ac-d4b9c25f6c3a.spm"),
             QStringLiteral("2266df70492162a249ab1c0154f929bd6098b246544c666c1a0d5a24dde7d2ea"), 803694},
            {QStringLiteral("trgvocab.enzh.spm"),
             QStringLiteral("20260522194157--52f509a0-ac8b-48bf-ba9f-0c61a064a00a--85418cc0-208e-440b-ac6f-c56d242ca430.spm"),
             QStringLiteral("22b91a4436d70b91ab8777c677252ab5fae2bc284d71f977df5206c110e3444c"), 751671}},
           gcsSplit(QStringLiteral("models/en-zh_hant/zh_hant_llmaat_finetune10M_qe8_f2_aQ8azdOMQOSBVjBDOVDIZQ/exported"), QStringLiteral("enzh_hant"))}}},
        {{QStringLiteral("ja"), QStringLiteral("日英互译"), QStringLiteral("约 100MB"),
          {QStringLiteral("ja-en"), QStringLiteral("en-ja")}},
         {{QStringLiteral("ja-en"),
           {{QStringLiteral("model.jaen.intgemm.alphas.bin"), QStringLiteral("2b066368-11b5-4cee-92e8-e6156b334f80.bin"),
             QStringLiteral("3a603e20bfe1be86071913f9e23ab5129075bc0a8490151020ac4821e4f17302"), 43977787},
            {QStringLiteral("lex.50.50.jaen.s2t.bin"), QStringLiteral("4e6b3270-8a2f-491d-b717-f99749328622.bin"),
             QStringLiteral("525f412f0d210536c2933c78ae395fa0bf2b5ee6cc5dda61ebc2e79410ebaee4"), 9348172},
            {QStringLiteral("vocab.jaen.spm"), QStringLiteral("6f4898e3-ebaa-4a79-a1af-93a4f65b96fa.spm"),
             QStringLiteral("5cb217758bae05877bb3f0c2f612e4e7c1e4cb03c10db11f4a47098d7ae62919"), 1443222}},
           gcsShared(QStringLiteral("models/ja-en/cjk_icu_base_U4VUAW3STh-bF0Sr-dX69g/exported"), QStringLiteral("jaen"))},
          {QStringLiteral("en-ja"),
           {{QStringLiteral("model.enja.intgemm.alphas.bin"), QStringLiteral("4e19636e-4644-4072-8a05-9ef695d4a3ae.bin"),
             QStringLiteral("59ae659f9bb63e4f81f474fe3c03d3f4499434b5f9e779fab7c12a45f31fd562"), 43849787},
            {QStringLiteral("lex.50.50.enja.s2t.bin"), QStringLiteral("87258444-8fac-4d3c-a175-9275e9d10ffa.bin"),
             QStringLiteral("edfb7eb47b98a2689b804ab3614c31b24f1257aa54b1154da3d85e1ae8152d9f"), 4128360},
            {QStringLiteral("srcvocab.enja.spm"), QStringLiteral("cdea5422-fe0d-4941-a653-ca090423e8f8.spm"),
             QStringLiteral("970c98d174fc01e0339fbabbf45af36a4be3f26f819ec1a5ea1189f71e091889"), 796275},
            {QStringLiteral("trgvocab.enja.spm"), QStringLiteral("5c1a663f-5736-4100-b681-c6737fe79cb5.spm"),
             QStringLiteral("3b3d9f8f3a034d98d0a476f1794fa79c01e4e98a967ceb6777a66ba2d03ec1e1"), 827144}},
           gcsSplit(QStringLiteral("models/en-ja/llmaat_finetune10M_qe8_f2_ApiGGQIwTKuF9i_k3n9Q2Q/exported"), QStringLiteral("enja"))}}},
        {{QStringLiteral("ko"), QStringLiteral("韩英互译"), QStringLiteral("约 101MB"),
          {QStringLiteral("ko-en"), QStringLiteral("en-ko")}},
         {{QStringLiteral("ko-en"),
           {{QStringLiteral("model.koen.intgemm.alphas.bin"), QStringLiteral("bf6d1f85-351f-4934-934d-8a7b0d118270.bin"),
             QStringLiteral("7cb30cbc0a86e242084756445268a2346136771c92b884d9b4ebb077f67d5507"), 43977787},
            {QStringLiteral("lex.50.50.koen.s2t.bin"), QStringLiteral("66a51334-41dd-4f08-bd22-6016035d6904.bin"),
             QStringLiteral("b26291f063ce216a74239275f0485534a38111203e59d42a2a56ba62d6eeb196"), 8617516},
            {QStringLiteral("vocab.koen.spm"), QStringLiteral("409950da-3a7f-4a0a-bd3e-9f655d7150eb.spm"),
             QStringLiteral("1c72b740ab793cdc3a8f16913dd6b4e806c77421077dd2d85edeb7be38418598"), 1410063}},
           gcsShared(QStringLiteral("models/ko-en/cjk_icu_base_BnKgBdd0Rzq87oUYN3L9-A/exported"), QStringLiteral("koen"))},
          {QStringLiteral("en-ko"),
           {{QStringLiteral("model.enko.intgemm.alphas.bin"), QStringLiteral("29e88605-8576-4a8e-be94-a5ebb4a738f7.bin"),
             QStringLiteral("ffe5ef2ce3f2e944055e35310bab186f6a70d533a0ee4394adf716a0e383afbb"), 43849787},
            {QStringLiteral("lex.50.50.enko.s2t.bin"), QStringLiteral("85738400-bea4-4284-ba4c-e47e465f5331.bin"),
             QStringLiteral("96efba97d4bb93ab362e5569bea0f115184d2f68d63b67305ee663c18e32fbeb"), 6449612},
            {QStringLiteral("srcvocab.enko.spm"), QStringLiteral("3d9dfbda-cd4f-445e-a69b-19e21e071385.spm"),
             QStringLiteral("8d4e3141868efd410eb86c2b60d41aa6bc6b46e4c4b2c0b85e3792493c69d802"), 791280},
            {QStringLiteral("trgvocab.enko.spm"), QStringLiteral("bef3bc40-bc91-4739-981d-c82a9d22fd31.spm"),
             QStringLiteral("2ece21b28dd7022d36127d17423a74dabf544787dfc1cf614f7b565f93a4a1d3"), 815353}},
           gcsShared(QStringLiteral("models/en-ko/cjk_hplt2_Fzrv_XPwTs6KVNkktUeuOA/exported"), QStringLiteral("enko"))}}},
        {{QStringLiteral("ru"), QStringLiteral("俄英互译"), QStringLiteral("约 69MB"),
          {QStringLiteral("ru-en"), QStringLiteral("en-ru")}},
         {{QStringLiteral("ru-en"),
           {{QStringLiteral("model.ruen.intgemm.alphas.bin"),
             QStringLiteral("20260901210056--9781ee2a-d15e-4fe8-893d-687193373fff--37b65106-c6cd-4ed2-a28e-3acd72725429.bin"),
             QStringLiteral("aa0efa194b3dbd2da129ba0b8db8ef139126cb0914e57072f62061294746f1e2"), 31561787},
            {QStringLiteral("lex.50.50.ruen.s2t.bin"),
             QStringLiteral("20260901210100--fd808a7b-0081-427d-83a5-7043bdd97a87--215ca362-0436-495d-b89d-542187b696cb.bin"),
             QStringLiteral("c944e753f298bbdf6506388de7257fb48cbd12c83e2807e2c284fc323771895b"), 4397908},
            {QStringLiteral("vocab.ruen.spm"),
             QStringLiteral("20260901210058--222363ca-4a98-48a9-9162-65acdffc2572--ba370dc8-709d-42cd-b68c-83b912bd3e38.spm"),
             QStringLiteral("de8af5f87e231ee4016cec4bb482e6b584cb1ca34dcb624fc7b8398f25bb35df"), 952371}},
           gcsShared(QStringLiteral("models/ru-en/spring-2024_QrcdYgbwS7e7xbhtOSdoNQ/exported"), QStringLiteral("ruen"))},
          {QStringLiteral("en-ru"),
           {{QStringLiteral("model.enru.intgemm.alphas.bin"), QStringLiteral("db6b48bb-b563-4ea1-bbf4-b033fa9cc482.bin"),
             QStringLiteral("184cb5cda528eeefc0f75f5d0035d787b71d74af135e3c5608d01ae02ecfb920"), 31561787},
            {QStringLiteral("lex.50.50.enru.s2t.bin"), QStringLiteral("e88cc45c-0e0b-45d3-a957-8d1ba3a9b5aa.bin"),
             QStringLiteral("4d91839726b960e70b6d05c53d0cffd16262832b1c0e1ea99d66f412dcc6a239"), 2774540},
            {QStringLiteral("vocab.enru.spm"), QStringLiteral("568807dd-9620-4c4d-a0b5-d651d64c0ab0.spm"),
             QStringLiteral("56ee63e14e8cb926c394242adc3ed7cc602644c3d33058cff2ce2959d52a6258"), 904455}},
           gcsShared(QStringLiteral("models/en-ru/student_base_AYqN3ysXRp2EGkEqeaA5Rg/exported"), QStringLiteral("enru"))}}},
        {{QStringLiteral("fr"), QStringLiteral("法英互译"), QStringLiteral("约 70MB"),
          {QStringLiteral("fr-en"), QStringLiteral("en-fr")}},
         {{QStringLiteral("fr-en"),
           {{QStringLiteral("model.fren.intgemm.alphas.bin"), QStringLiteral("8ef78b1c-df6c-49fc-8cae-cf8c0c2a6630.bin"),
             QStringLiteral("15f997bc0d13808b0b0fbd0786e684a3c8a52adcd8071844b76123fdacbf2b90"), 31561787},
            {QStringLiteral("lex.50.50.fren.s2t.bin"), QStringLiteral("c4d99496-81bf-480f-b0bb-3aebacdcbe8e.bin"),
             QStringLiteral("87c6752ea908f5f0347c10ac0cf7d80d9c2f4f20c81c90168f3e8230b56d4440"), 4824120},
            {QStringLiteral("vocab.fren.spm"), QStringLiteral("11ecb9da-60dd-4b39-aa12-27883099294b.spm"),
             QStringLiteral("783abf3abe075afdf8d85d233994bef2c3a064e935ab1bed946820aff6ac002a"), 814404}},
           gcsShared(QStringLiteral("models/fr-en/retrain_hr_EFgIftH_RrCyzl5gjemVNg/exported"), QStringLiteral("fren"))},
          {QStringLiteral("en-fr"),
           {{QStringLiteral("model.enfr.intgemm.alphas.bin"), QStringLiteral("e0d7f3ee-163a-4b0a-8e44-8b208b39477d.bin"),
             QStringLiteral("6322e296d4fecfe395a8d5723da4ec37ecbe6d7613bb1dfcf4b28e2a47498b68"), 31561787},
            {QStringLiteral("lex.50.50.enfr.s2t.bin"), QStringLiteral("293d1823-ff05-48c9-837b-cff8fd33f197.bin"),
             QStringLiteral("2585ed98d3af0bc949865aedeb390493d591f56870814376e73e4144c41ed059"), 4372936},
            {QStringLiteral("vocab.enfr.spm"), QStringLiteral("c7c1bcf3-71f6-425a-a6ed-403bd9a0a759.spm"),
             QStringLiteral("783abf3abe075afdf8d85d233994bef2c3a064e935ab1bed946820aff6ac002a"), 814404}},
           gcsShared(QStringLiteral("models/en-fr/retrain_hr_NLIxDbE1TBGyOTI-zwZagw/exported"), QStringLiteral("enfr"))}}},
        {{QStringLiteral("es"), QStringLiteral("西英互译"), QStringLiteral("约 70MB"),
          {QStringLiteral("es-en"), QStringLiteral("en-es")}},
         {{QStringLiteral("es-en"),
           {{QStringLiteral("model.esen.intgemm.alphas.bin"), QStringLiteral("d7256ea9-7731-4f15-866c-62998eef93b9.bin"),
             QStringLiteral("4aed7734152ae0045d1a69ae49c86cfda18f53c61f90e95e1d1de1c7c7c3b033"), 31561787},
            {QStringLiteral("lex.50.50.esen.s2t.bin"), QStringLiteral("a55a9cf2-8a8c-4942-a528-91e93d081746.bin"),
             QStringLiteral("e2610211d3b9577d012638fe7e7e74ed7b4b708ce96b9e792e67c282a6492daa"), 4636248},
            {QStringLiteral("vocab.esen.spm"), QStringLiteral("8695cc3d-7897-4c29-808b-bc983a93d1cd.spm"),
             QStringLiteral("5ae254fa9b15aa182e70fd2a6186b1333c63a29a48043a9224c6aa4fcac058ad"), 816054}},
           gcsShared(QStringLiteral("models/es-en/retrain_hr_HbNjJ60BTwmVTbhfFxuduA/exported"), QStringLiteral("esen"))},
          {QStringLiteral("en-es"),
           {{QStringLiteral("model.enes.intgemm.alphas.bin"), QStringLiteral("a4ba0e94-16de-4058-9a44-5bbbbb3c8640.bin"),
             QStringLiteral("3b1c399511c01c84c36fae5c0524df44096288efdc8236e182b5c97d7ad2244c"), 31561787},
            {QStringLiteral("lex.50.50.enes.s2t.bin"), QStringLiteral("1834a61e-0331-4c4a-bbc0-dda02afa8188.bin"),
             QStringLiteral("7d51237c0a07027dcd61643cfbbb0f8c48597d19907ef53d2cae9d6bec2cf25c"), 4198436},
            {QStringLiteral("vocab.enes.spm"), QStringLiteral("170634fd-511a-4a28-b723-0a1025c67feb.spm"),
             QStringLiteral("5ae254fa9b15aa182e70fd2a6186b1333c63a29a48043a9224c6aa4fcac058ad"), 816054}},
           gcsShared(QStringLiteral("models/en-es/retrain_hr_fix_names_CUAEXUHoQum_cFqh-ZAryw/exported"), QStringLiteral("enes"))}}},
        {{QStringLiteral("de"), QStringLiteral("德英互译"), QStringLiteral("约 71MB"),
          {QStringLiteral("de-en"), QStringLiteral("en-de")}},
         {{QStringLiteral("de-en"),
           {{QStringLiteral("model.deen.intgemm.alphas.bin"), QStringLiteral("f44b1b1b-9df6-4ece-971e-0e5ce96fae54.bin"),
             QStringLiteral("3e6f7c2c2425d10824797270b382bee718ff34af2cab9308841c82ca46dc6f20"), 31561787},
            {QStringLiteral("lex.50.50.deen.s2t.bin"), QStringLiteral("d0e4efcb-6145-43db-a69e-568904cc2925.bin"),
             QStringLiteral("113b98460468360cca68c042e1cddf49c4e1931cbb975ed04349c9a3bd607010"), 4945796},
            {QStringLiteral("vocab.deen.spm"), QStringLiteral("8ad4d93e-21e6-4862-81d5-c1c3a7d0767b.spm"),
             QStringLiteral("69f730becafa48e3bb2c244eab66456877c08959a02f2bd5519b5a3088b62f9c"), 810073}},
           gcsShared(QStringLiteral("models/de-en/retrain_hr2_WZOW24i4QJmIib61LeHfwg/exported"), QStringLiteral("deen"))},
          {QStringLiteral("en-de"),
           {{QStringLiteral("model.ende.intgemm.alphas.bin"), QStringLiteral("23db71e7-b6d9-45eb-a47d-0290d7d8ef63.bin"),
             QStringLiteral("8df29d9494d19f47fd5d97c6a73474c6f657e9f81c1a607c431d02befdf3810f"), 31561787},
            {QStringLiteral("lex.50.50.ende.s2t.bin"), QStringLiteral("bc072b1a-7749-43f7-9fe0-34a6dff10c4a.bin"),
             QStringLiteral("7ed39f1cffbd68a27ddf05bbfe068de2060f1d7e69f1a20e27ae923551dd7393"), 4347672},
            {QStringLiteral("vocab.ende.spm"), QStringLiteral("261225ea-5a52-455b-981c-7d09c6e6da3c.spm"),
             QStringLiteral("69f730becafa48e3bb2c244eab66456877c08959a02f2bd5519b5a3088b62f9c"), 810073}},
           gcsShared(QStringLiteral("models/en-de/retrain_hr_fix_names_SCgGhxUPQ2WAECHLRtzrMg/exported"), QStringLiteral("ende"))}}},
    };
    return specs;
}

const PackAssetSpec* specById(const QString& packId)
{
    for (const auto& spec : allSpecs()) {
        if (spec.info.id == packId) return &spec;
    }
    return nullptr;
}

QString runtimeRid()
{
#if defined(Q_OS_MACOS) && (defined(__aarch64__) || defined(_M_ARM64))
    return QStringLiteral("osx-arm64");
#elif defined(Q_OS_MACOS) && (defined(__x86_64__) || defined(_M_X64))
    return QStringLiteral("osx-x64");
#elif defined(Q_OS_WIN) && (defined(__aarch64__) || defined(_M_ARM64))
    return QStringLiteral("win-arm64");
#elif defined(Q_OS_WIN) && (defined(__x86_64__) || defined(_M_X64))
    return QStringLiteral("win-x64");
#elif defined(Q_OS_LINUX) && (defined(__aarch64__) || defined(_M_ARM64))
    return QStringLiteral("linux-arm64");
#elif defined(Q_OS_LINUX) && defined(__x86_64__)
    return QStringLiteral("linux-x64");
#else
    return {};
#endif
}

QString runtimeFileName()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("libbergamot.dylib");
#elif defined(Q_OS_WIN)
    return QStringLiteral("bergamot.dll");
#else
    return QStringLiteral("libbergamot.so");
#endif
}

QString rootDirectory()
{
    return QDir(ModelManager::directory()).filePath(QStringLiteral("translate"));
}

QString runtimeDirectory()
{
    return QDir(rootDirectory()).filePath(QStringLiteral("runtime"));
}

QString pairConfigPath(const QString& pairId)
{
    return QDir(QDir(modelsDirectory()).filePath(pairId)).filePath(kConfigFileName);
}

QString baseLangCode(const QString& lang)
{
    const QString lower = lang.trimmed().toLower();
    if (lower == QStringLiteral("zh") || lower == QStringLiteral("zh-cn") || lower == QStringLiteral("zh-hans")) {
        return QStringLiteral("zh");
    }
    if (lower == QStringLiteral("zh-tw") || lower == QStringLiteral("zh-hant") || lower == QStringLiteral("zh_hant")) {
        return QStringLiteral("zh_hant");
    }
    return lower;
}

QString packNameForPair(const QString& pairId)
{
    for (const auto& spec : allSpecs()) {
        if (spec.info.pairIds.contains(pairId)) return spec.info.name;
    }
    return pairId;
}

bool writeConfigForPairDir(const QString& pairDir)
{
    const QDir dir(pairDir);
    QString model, lex, vocab0, vocab1, sharedVocab;
    for (const auto& entry : dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
        const QString name = entry.fileName();
        if (name.startsWith(QStringLiteral("model.")) && name.endsWith(QStringLiteral(".bin"))) model = name;
        else if (name.startsWith(QStringLiteral("lex.")) && name.endsWith(QStringLiteral(".bin"))) lex = name;
        else if (name.startsWith(QStringLiteral("vocab.")) && name.endsWith(QStringLiteral(".spm"))) sharedVocab = name;
        else if (name.startsWith(QStringLiteral("srcvocab.")) && name.endsWith(QStringLiteral(".spm"))) vocab0 = name;
        else if (name.startsWith(QStringLiteral("trgvocab.")) && name.endsWith(QStringLiteral(".spm"))) vocab1 = name;
    }
    if (model.isEmpty() || lex.isEmpty()) return false;
    if (!sharedVocab.isEmpty()) vocab0 = vocab1 = sharedVocab;
    if (vocab0.isEmpty() || vocab1.isEmpty()) return false;

    QByteArray yml;
    yml += "relative-paths: true\nmodels:\n- " + model.toUtf8();
    yml += "\nvocabs:\n- " + vocab0.toUtf8();
    yml += "\n- " + vocab1.toUtf8();
    yml += "\nshortlist:\n- " + lex.toUtf8();
    yml += "\n- false\n"
           "beam-size: 1\n"
           "normalize: 1.0\n"
           "word-penalty: 0\n"
           "max-length-break: 128\n"
           "mini-batch-words: 1024\n"
           "workspace: 128\n"
           "max-length-factor: 2.0\n"
           "skip-cost: true\n"
           "cpu-threads: 0\n"
           "quiet: true\n"
           "quiet-translation: true\n"
           "gemm-precision: int8shiftAlphaAll\n"
           "alignment: soft\n";

    QFile file(dir.filePath(kConfigFileName));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return file.write(yml) == yml.size();
}

using BergInitFn = void* (*)(const char** configPaths, int numPaths);
using BergTranslateFn = char* (*)(void* translator, const char* text, bool html);
using BergFreeFn = void (*)(void* translator);

struct LoadedBergamot
{
    std::mutex mutex;
    std::unique_ptr<QLibrary> library;
    BergInitFn init = nullptr;
    BergTranslateFn translate = nullptr;
    BergFreeFn freeHandle = nullptr;
    void* handle = nullptr;
    QString key;
    QString loadedRuntimePath;

    ~LoadedBergamot();
};

LoadedBergamot& engineState()
{
    static LoadedBergamot state;
    return state;
}

void unloadLocked(LoadedBergamot& state);

IdleReleaseScheduler& idleScheduler()
{
    static IdleReleaseScheduler scheduler(120'000, [](quint64 expectedGeneration) {
        auto& state = engineState();
        std::lock_guard<std::mutex> lock(state.mutex);
        if (!idleScheduler().isIdleAt(expectedGeneration)) return;
        if (state.handle || state.library) {
            unloadLocked(state);
            qCInfo(logText) << "Unloaded idle offline translation runtime";
        }
    });
    return scheduler;
}

void unloadLocked(LoadedBergamot& state)
{
    if (state.handle && state.freeHandle) state.freeHandle(state.handle);
    state.handle = nullptr;
    if (state.library) {
        state.library->unload();
        state.library.reset();
    }
    state.init = nullptr;
    state.translate = nullptr;
    state.freeHandle = nullptr;
    state.key.clear();
    state.loadedRuntimePath.clear();
}

LoadedBergamot::~LoadedBergamot()
{
    std::lock_guard<std::mutex> lock(mutex);
    unloadLocked(*this);
}

void freeTranslatedBuffer(char* raw)
{
    if (!raw) return;
#ifdef Q_OS_WIN
    CoTaskMemFree(raw);
#else
    std::free(raw);
#endif
}

bool acquireEngineLocked(LoadedBergamot& state, const QString& key, const QList<QByteArray>& configPaths, QString* error)
{
    const QString libPath = runtimePath();
    if (state.handle && state.key == key && state.loadedRuntimePath == libPath) {
        return true;
    }
    unloadLocked(state);

    if (!OfflineModelDownloader::verifyNativeLibraryBinary(libPath, error)) {
        return false;
    }

    const OfflineModelDownloader::ScopedDllSearchDirectory dllSearch(runtimeDirectory());
    auto lib = std::make_unique<QLibrary>(libPath);
    if (!lib->load()) {
        if (error) *error = QStringLiteral("无法加载离线翻译运行库：%1").arg(lib->errorString());
        return false;
    }
    auto initFn = reinterpret_cast<BergInitFn>(lib->resolve("translator_initialize"));
    auto translateFn = reinterpret_cast<BergTranslateFn>(lib->resolve("translator_translate"));
    auto freeFn = reinterpret_cast<BergFreeFn>(lib->resolve("translator_free"));
    if (!initFn || !translateFn || !freeFn) {
        lib->unload();
        if (error) *error = QStringLiteral("离线翻译运行库符号不完整，请重新下载语言包。");
        return false;
    }

    std::vector<const char*> cpaths;
    cpaths.reserve(size_t(configPaths.size()));
    for (const auto& path : configPaths) cpaths.push_back(path.constData());

    void* handle = initFn(cpaths.data(), int(cpaths.size()));
    if (!handle) {
        lib->unload();
        if (error) *error = QStringLiteral("离线翻译引擎初始化失败，请检查语言包文件是否完整。");
        return false;
    }

    state.library = std::move(lib);
    state.init = initFn;
    state.translate = translateFn;
    state.freeHandle = freeFn;
    state.handle = handle;
    state.key = key;
    state.loadedRuntimePath = libPath;
    return true;
}

QString translateSingleLocked(LoadedBergamot& state, const QString& input)
{
    if (input.trimmed().isEmpty()) return input;
    const QByteArray utf8 = input.toUtf8();
    char* raw = state.translate(state.handle, utf8.constData(), false);
    if (!raw) return {};
    QString translated = QString::fromUtf8(raw);
    freeTranslatedBuffer(raw);
    return translated;
}

} // namespace

const QList<OfflineTranslationPackInfo>& packs()
{
    static const QList<OfflineTranslationPackInfo> list = [] {
        QList<OfflineTranslationPackInfo> out;
        for (const auto& spec : allSpecs()) out.append(spec.info);
        return out;
    }();
    return list;
}

QString packName(const QString& packId)
{
    if (const auto* spec = specById(packId)) return spec->info.name;
    return packId;
}

bool isPlatformSupported()
{
    return !runtimeRid().isEmpty();
}

QString unsupportedReason()
{
    return QStringLiteral("当前系统架构暂未提供离线翻译预编译运行库。");
}

QString runtimePath()
{
    return QDir(runtimeDirectory()).filePath(runtimeFileName());
}

QString modelsDirectory()
{
    return QDir(rootDirectory()).filePath(QStringLiteral("models"));
}

bool isRuntimeInstalled()
{
    const QFileInfo info(runtimePath());
    return info.isFile() && info.size() > 512 * 1024;
}

bool isPackInstalled(const QString& packId)
{
    if (!isRuntimeInstalled()) return false;
    const auto* spec = specById(packId);
    if (!spec) return false;
    for (const auto& pair : spec->pairs) {
        const QFileInfo cfg(pairConfigPath(pair.pairId));
        if (!cfg.isFile() || cfg.size() <= 0) return false;
    }
    return true;
}

QStringList installedPacks()
{
    QStringList out;
    if (!isRuntimeInstalled()) return out;
    for (const auto& spec : allSpecs()) {
        if (isPackInstalled(spec.info.id)) out.append(spec.info.id);
    }
    return out;
}

bool isAnyPackInstalled()
{
    return !installedPacks().isEmpty();
}

QStringList resolvePairIds(const QString& sourceLang, const QString& targetLang)
{
    const QString s = baseLangCode(sourceLang);
    const QString t = baseLangCode(targetLang);
    if (s.isEmpty() || t.isEmpty() || s == t || s == QStringLiteral("auto") || t == QStringLiteral("auto")) {
        return {};
    }
    if (t == QStringLiteral("en")) return {s + QStringLiteral("-en")};
    if (s == QStringLiteral("en")) return {QStringLiteral("en-") + t};
    return {s + QStringLiteral("-en"), QStringLiteral("en-") + t};
}

QString missingPackMessage(const QString& sourceLang, const QString& targetLang)
{
    if (!isPlatformSupported()) return unsupportedReason();
    if (!isRuntimeInstalled()) {
        return QStringLiteral("离线翻译尚未安装，请先在「功能设置 → 识别与翻译」中下载离线翻译语言包。");
    }
    const auto pairs = resolvePairIds(sourceLang, targetLang);
    if (pairs.isEmpty()) {
        return QStringLiteral("离线翻译暂不支持该语言方向（请指定源语言与目标语言）。");
    }
    QStringList missing;
    for (const auto& pairId : pairs) {
        const QFileInfo cfg(pairConfigPath(pairId));
        if (!cfg.isFile() || cfg.size() <= 0) {
            const QString name = packNameForPair(pairId);
            if (!missing.contains(name)) missing.append(name);
        }
    }
    if (!missing.isEmpty()) {
        return QStringLiteral("缺少离线语言包（%1），请先在「功能设置 → 识别与翻译」中下载。").arg(missing.join(QStringLiteral("、")));
    }
    return {};
}

QStringList expectedPackSha256s(const QString& packId)
{
    QStringList out;
    const auto* spec = specById(packId);
    if (!spec) return out;
    for (const auto& pair : spec->pairs) {
        for (const auto& file : pair.cdnFiles) out.append(file.sha256);
    }
    return out;
}

bool installPackSync(const QString& packId, const std::atomic<bool>& cancelled,
                     const std::function<void(const OfflineTranslationProgress&)>& onProgress,
                     QString* error)
{
    if (!isPlatformSupported()) {
        if (error) *error = unsupportedReason();
        return false;
    }
    const auto* spec = specById(packId);
    if (!spec) {
        if (error) *error = QStringLiteral("未知的离线翻译语言包：%1").arg(packId);
        return false;
    }
    if (isPackInstalled(packId)) {
        if (onProgress) onProgress({1.0, QStringLiteral("已安装"), false});
        return true;
    }

    const bool needRuntime = !isRuntimeInstalled();
    const double runtimeWeight = needRuntime ? 0.45 : 0.0;
    const double modelsWeight = 1.0 - runtimeWeight;
    double baseFraction = 0.0;

    if (needRuntime) {
        const QString rDir = runtimeDirectory();
        const QString tmpDir = QDir(rDir).filePath(QStringLiteral("_pkg"));
        QDir(tmpDir).removeRecursively();
        QDir().mkpath(tmpDir);
        const QString nupkgPath = QDir(tmpDir).filePath(QStringLiteral("bergamot.nupkg"));

        if (onProgress) onProgress({0.0, QStringLiteral("正在准备离线翻译引擎…"), true});
        OfflineModelDownloader::DownloadOptions runtimeOpts;
        runtimeOpts.connectTimeoutMs = 15000;
        runtimeOpts.stallTimeoutMs = 45000;
        runtimeOpts.maxRetries = 3;
        const bool downloaded = OfflineModelDownloader::downloadFile(
            kBergamotNupkgUrl,
            nupkgPath,
            cancelled,
            [&](qint64 got, qint64 total) {
                if (!onProgress) return;
                if (got <= 0) {
                    onProgress({0.0, QStringLiteral("正在准备离线翻译引擎…"), true});
                    return;
                }
                const double part = total > 0 ? double(got) / double(total) : 0.0;
                const int pct = total > 0 ? qBound(0, qRound(part * 100.0), 100) : 0;
                onProgress({part * runtimeWeight * 0.85,
                            total > 0 ? QStringLiteral("正在下载离线翻译引擎（%1%）…").arg(pct)
                                      : QStringLiteral("正在下载离线翻译引擎…"),
                            total <= 0});
            },
            error,
            runtimeOpts);
        if (!downloaded) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        if (onProgress) onProgress({runtimeWeight * 0.9, QStringLiteral("正在安装离线翻译引擎…"), false});
        const QString stageDir = QDir(tmpDir).filePath(QStringLiteral("native"));
        const QString glob = QStringLiteral("runtimes/%1/native/*").arg(runtimeRid());
        if (!OfflineModelDownloader::extractZipPrefixFlat(nupkgPath, glob, stageDir, error, &cancelled)) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        const QString stagedRuntime = QDir(stageDir).filePath(runtimeFileName());
        if (!OfflineModelDownloader::verifyNativeLibraryBinary(stagedRuntime, error)) {
            QDir(tmpDir).removeRecursively();
            return false;
        }
        {
            std::unique_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
            release();
            QDir().mkpath(rDir);
            for (const auto& entry : QDir(stageDir).entryInfoList(QDir::Files | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
                const QString dst = QDir(rDir).filePath(entry.fileName());
                const QString staged = dst + QStringLiteral(".staging");
                QFile::remove(staged);
                if (!QFile::copy(entry.absoluteFilePath(), staged)
                    || !OfflineModelDownloader::replaceFileAtomically(staged, dst, error)) {
                    QFile::remove(staged);
                    QDir(tmpDir).removeRecursively();
                    return false;
                }
            }
            if (!OfflineModelDownloader::writeSha256Sidecar(runtimePath(), error)) {
                QDir(tmpDir).removeRecursively();
                return false;
            }
        }
        QDir(tmpDir).removeRecursively();
        if (!isRuntimeInstalled()) {
            if (error) *error = QStringLiteral("引擎包中未找到当前平台运行库（%1）。").arg(runtimeRid());
            return false;
        }
        baseFraction = runtimeWeight;
    }

    const int pairCount = qMax(1, int(spec->pairs.size()));
    for (int pairIndex = 0; pairIndex < spec->pairs.size(); ++pairIndex) {
        const auto& pair = spec->pairs.at(pairIndex);
        const QString direction = pairDirectionLabel(pair.pairId);
        const QString pairDir = QDir(modelsDirectory()).filePath(pair.pairId);
        const bool pairPreexisted = QFileInfo(pairConfigPath(pair.pairId)).isFile();
        if (pairPreexisted) {
            qCInfo(logText) << "Skipping already installed offline translation pair" << pair.pairId;
            continue;
        }
        const double pairStart = baseFraction + modelsWeight * (double(pairIndex) / pairCount);
        const double pairSpan = modelsWeight / pairCount;

        auto cleanupPartialPair = [&] {
            QDir(pairDir).removeRecursively();
        };

        auto downloadViaMozillaCdn = [&](QString* cdnError) -> bool {
            if (pair.cdnFiles.isEmpty()) return false;
            QDir().mkpath(pairDir);
            qint64 pairTotalBytes = 0;
            for (const auto& file : pair.cdnFiles) pairTotalBytes += qMax<qint64>(1, file.sizeBytes);
            qint64 doneBytes = 0;

            for (const auto& file : pair.cdnFiles) {
                if (cancelled.load()) {
                    if (cdnError) *cdnError = QStringLiteral("已取消下载。");
                    return false;
                }
                const QString outPath = QDir(pairDir).filePath(file.fileName);
                const qint64 expectedSize = qMax<qint64>(1, file.sizeBytes);
                if (QFileInfo(outPath).isFile() && OfflineModelDownloader::verifyFileSha256(outPath, file.sha256)) {
                    doneBytes += expectedSize;
                    continue;
                }
                if (onProgress) {
                    if (doneBytes <= 0) {
                        onProgress({pairStart, QStringLiteral("正在准备 %1 模型…").arg(direction), true});
                    } else {
                        const double dirRatio = qBound(0.0, double(doneBytes) / double(pairTotalBytes), 1.0);
                        onProgress({pairStart + pairSpan * dirRatio,
                                    QStringLiteral("正在下载 %1 模型（%2%）…")
                                        .arg(direction).arg(qBound(0, qRound(dirRatio * 100.0), 100)),
                                    false});
                    }
                }
                OfflineModelDownloader::DownloadOptions opts;
                opts.expectedSha256 = file.sha256;
                opts.connectTimeoutMs = 15000;
                opts.stallTimeoutMs = 45000;
                opts.maxRetries = 3;
                const bool ok = OfflineModelDownloader::downloadFile(
                    kMozillaCdnBase + file.location,
                    outPath,
                    cancelled,
                    [&](qint64 got, qint64 total) {
                        if (!onProgress) return;
                        if (got <= 0 && doneBytes <= 0) {
                            onProgress({pairStart, QStringLiteral("正在准备 %1 模型…").arg(direction), true});
                            return;
                        }
                        const qint64 filePortion = total > 0
                            ? qMin(expectedSize, qRound64(double(got) / double(total) * double(expectedSize)))
                            : qMin(expectedSize, got);
                        const double dirRatio = qBound(0.0, double(doneBytes + filePortion) / double(pairTotalBytes), 1.0);
                        onProgress({pairStart + pairSpan * dirRatio,
                                    QStringLiteral("正在下载 %1 模型（%2%）…")
                                        .arg(direction).arg(qBound(0, qRound(dirRatio * 100.0), 100)),
                                    false});
                    },
                    cdnError,
                    opts);
                if (!ok) return false;
                doneBytes += expectedSize;
            }
            return true;
        };

        auto downloadViaGcsFallback = [&](QString* gcsError) -> bool {
            if (pair.gcsFiles.isEmpty()) return false;
            cleanupPartialPair();
            QDir().mkpath(pairDir);
            const int gcsCount = int(pair.gcsFiles.size());
            for (int i = 0; i < gcsCount; ++i) {
                if (cancelled.load()) {
                    if (gcsError) *gcsError = QStringLiteral("已取消下载。");
                    return false;
                }
                const QString& rel = pair.gcsFiles.at(i);
                const QString gzName = QFileInfo(rel).fileName();
                const QString outName = gzName.endsWith(QStringLiteral(".gz")) ? gzName.left(gzName.size() - 3) : gzName;
                const QString gzPath = QDir(pairDir).filePath(gzName);
                const QString outPath = QDir(pairDir).filePath(outName);
                const double itemRatioStart = double(i) / gcsCount;
                const double itemRatioSpan = 1.0 / gcsCount;
                if (onProgress && i == 0) {
                    onProgress({pairStart, QStringLiteral("正在准备 %1 模型…").arg(direction), true});
                }
                OfflineModelDownloader::DownloadOptions opts;
                opts.connectTimeoutMs = 12000;
                opts.stallTimeoutMs = 45000;
                opts.maxRetries = 1;
                const bool ok = OfflineModelDownloader::downloadFile(
                    kGcsBase + rel,
                    gzPath,
                    cancelled,
                    [&](qint64 got, qint64 total) {
                        if (!onProgress) return;
                        if (got <= 0 && i == 0) {
                            onProgress({pairStart, QStringLiteral("正在准备 %1 模型…").arg(direction), true});
                            return;
                        }
                        const double part = total > 0 ? double(got) / double(total) : 0.0;
                        const double dirRatio = qBound(0.0, itemRatioStart + part * itemRatioSpan * 0.9, 1.0);
                        onProgress({pairStart + pairSpan * dirRatio,
                                    QStringLiteral("正在下载 %1 模型（%2%）…")
                                        .arg(direction).arg(qBound(0, qRound(dirRatio * 100.0), 100)),
                                    false});
                    },
                    gcsError,
                    opts);
                if (!ok) {
                    QFile::remove(gzPath);
                    return false;
                }
                if (onProgress) {
                    const double dirRatio = qBound(0.0, itemRatioStart + itemRatioSpan * 0.95, 1.0);
                    onProgress({pairStart + pairSpan * dirRatio,
                                QStringLiteral("正在安装 %1 模型…").arg(direction),
                                false});
                }
                if (!OfflineModelDownloader::extractGzip(gzPath, outPath, gcsError, &cancelled)) {
                    QFile::remove(gzPath);
                    return false;
                }
                QFile::remove(gzPath);
            }
            return true;
        };

        QString cdnError;
        bool pairOk = downloadViaMozillaCdn(&cdnError);
        if (!pairOk && !cancelled.load()) {
            qCInfo(logText) << "Mozilla CDN download failed for pair" << pair.pairId << "(" << cdnError << "); trying GCS fallback";
            QString gcsError;
            pairOk = downloadViaGcsFallback(&gcsError);
            if (!pairOk && error) {
                *error = cdnError.isEmpty() ? gcsError : cdnError;
            }
        } else if (!pairOk && error) {
            *error = cdnError;
        }
        if (!pairOk) {
            cleanupPartialPair();
            return false;
        }

        {
            std::unique_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
            if (!writeConfigForPairDir(pairDir)) {
                cleanupPartialPair();
                if (error) *error = QStringLiteral("无法生成语言包配置：%1").arg(pair.pairId);
                return false;
            }
        }
    }

    if (onProgress) onProgress({1.0, QStringLiteral("安装完成"), false});
    return true;
}

bool uninstallPack(const QString& packId)
{
    const auto* spec = specById(packId);
    if (!spec) return false;
    std::unique_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
    release();
    bool ok = true;
    for (const auto& pair : spec->pairs) {
        QDir pairDir(QDir(modelsDirectory()).filePath(pair.pairId));
        if (pairDir.exists() && !pairDir.removeRecursively()) ok = false;
    }
    if (ok && !isAnyPackInstalled()) {
        QDir rootDir(rootDirectory());
        if (rootDir.exists() && !rootDir.removeRecursively()) ok = false;
    }
    return ok;
}

void release()
{
    idleScheduler().cancel();
    auto& state = engineState();
    std::lock_guard<std::mutex> lock(state.mutex);
    unloadLocked(state);
}

void setIdleUnloadTimeoutMs(int ms)
{
    idleScheduler().setTimeoutMs(ms);
}

int idleUnloadTimeoutMs()
{
    return idleScheduler().timeoutMs();
}

OfflineTranslationResult translateSync(const QString& sourceLang, const QString& targetLang,
                                       const QString& text, const QStringList& parts)
{
    std::shared_lock<std::shared_mutex> storageLock(ModelManager::storageMutex());
    const QString missing = missingPackMessage(sourceLang, targetLang);
    if (!missing.isEmpty()) return {.error = missing};

    const auto pairs = resolvePairIds(sourceLang, targetLang);
    QList<QByteArray> configs;
    configs.reserve(pairs.size());
    for (const auto& pairId : pairs) {
        configs.append(pairConfigPath(pairId).toUtf8());
    }
    const QString key = pairs.join(u',');

    const IdleReleaseScheduler::ActiveGuard activeGuard(idleScheduler());
    auto& state = engineState();
    std::lock_guard<std::mutex> lock(state.mutex);
    QString initError;
    if (!acquireEngineLocked(state, key, configs, &initError)) {
        return {.error = initError};
    }

    if (parts.isEmpty()) {
        const QStringList lines = text.split(u'\n');
        QStringList outLines;
        outLines.reserve(lines.size());
        for (const auto& line : lines) {
            outLines.append(translateSingleLocked(state, line));
        }
        const QString joined = outLines.join(u'\n');
        if (joined.trimmed().isEmpty()) {
            return {.error = QStringLiteral("离线翻译未返回有效译文。")};
        }
        return {.text = joined};
    }

    QStringList translatedParts;
    translatedParts.reserve(parts.size());
    for (const auto& part : parts) {
        translatedParts.append(translateSingleLocked(state, part));
    }
    const QString joined = translatedParts.join(QStringLiteral("\n\n"));
    if (joined.trimmed().isEmpty()) {
        return {.error = QStringLiteral("离线翻译未返回有效译文。")};
    }
    return {.text = joined, .parts = std::move(translatedParts)};
}

} // namespace OfflineTranslation
