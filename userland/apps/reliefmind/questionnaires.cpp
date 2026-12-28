/* SPDX-License-Identifier: Apache-2.0 */
#include "assessment.h"

namespace mind {
namespace {
// The English stems and anchors follow the cited instruments. The Chinese
// and Japanese texts are ReliefOS translations, without validation claims.
constexpr Text last_two_weeks = {
    "Over the last 2 weeks, how often have you been bothered by any of the following problems?",
    "过去两周内，下列问题有多频繁地困扰你？",
    "過去2週間に、以下の問題でどのくらい頻繁に悩まされましたか。"
};
constexpr Text frequency[] = {
    {"Not at all", "完全没有", "まったくない"},
    {"Several days", "有几天", "数日"},
    {"More than half the days", "超过一半的天数", "半分以上の日"},
    {"Nearly every day", "几乎每天", "ほとんど毎日"}
};
constexpr Text impact_options[] = {
    {"Not difficult at all", "完全没有困难", "まったく困難ではない"},
    {"Somewhat difficult", "有些困难", "やや困難"},
    {"Very difficult", "很困难", "非常に困難"},
    {"Extremely difficult", "极其困难", "きわめて困難"}
};
constexpr Text impact_question = {
    "If you checked off any problems, how difficult have these problems made it for you to do your work, take care of things at home, or get along with other people?",
    "如果你勾选了任何问题，这些问题给你的工作、家务或与他人相处造成了多大困难？",
    "当てはまる問題があった場合、仕事、家のこと、人との付き合いにどの程度の支障がありましたか。"
};
constexpr Text phq9[] = {
    {"Little interest or pleasure in doing things", "做事没什么兴趣或乐趣", "物事にほとんど興味がない、または楽しめない"},
    {"Feeling down, depressed, or hopeless", "感到情绪低落、沮丧或绝望", "気分が落ち込む、憂うつになる、または絶望的になる"},
    {"Trouble falling or staying asleep, or sleeping too much", "入睡困难、睡不安稳或睡得太多", "寝つけない、眠りを保てない、または眠りすぎる"},
    {"Feeling tired or having little energy", "感到疲倦或没有精力", "疲れを感じる、または気力がわかない"},
    {"Poor appetite or overeating", "食欲不振或吃得过多", "食欲がない、または食べすぎる"},
    {"Feeling bad about yourself — or that you are a failure or have let yourself or your family down",
     "觉得自己很糟糕、很失败，或让自己或家人失望", "自分を否定的に感じる、自分は失敗者だと思う、または自分や家族を失望させたと感じる"},
    {"Trouble concentrating on things, such as reading the newspaper or watching television",
     "难以集中注意力，例如看报纸或看电视时", "新聞を読んだりテレビを見たりすることに集中できない"},
    {"Moving or speaking so slowly that other people could have noticed? Or the opposite — being so fidgety or restless that you have been moving around a lot more than usual",
     "动作或说话慢到别人可能注意到了。或者正好相反，烦躁或坐立不安，活动比平时多得多",
     "他の人が気づくほど動作や話し方が遅くなる。逆に、そわそわして落ち着かず、普段よりずっと動き回る"},
    {"Thoughts that you would be better off dead or of hurting yourself in some way",
     "觉得死了更好，或想到以某种方式伤害自己", "死んだほうがましだ、または自分を何らかの方法で傷つけたいと思う"}
};
constexpr Text gad7[] = {
    {"Feeling nervous, anxious, or on edge", "感到紧张、焦虑或不安", "神経過敏、不安、または緊張を感じる"},
    {"Not being able to stop or control worrying", "无法停止或控制担忧", "心配するのをやめられない、または心配をコントロールできない"},
    {"Worrying too much about different things", "对各种事情过度担忧", "さまざまなことを心配しすぎる"},
    {"Trouble relaxing", "难以放松", "リラックスするのが難しい"},
    {"Being so restless that it is hard to sit still", "坐立不安，难以安静坐着", "落ち着かず、じっと座っているのが難しい"},
    {"Becoming easily annoyed or irritable", "容易烦恼或急躁", "いらいらしやすい、または怒りっぽくなる"},
    {"Feeling afraid, as if something awful might happen", "感到害怕，仿佛要发生可怕的事", "何か恐ろしいことが起こりそうで怖くなる"}
};
constexpr Text phq15[] = {
    {"Stomach pain", "胃痛", "胃の痛み"},
    {"Back pain", "背痛", "背中の痛み"},
    {"Pain in your arms, legs, or joints (knees, hips, etc.)", "手臂、腿或关节（膝、髋等）疼痛", "腕、脚、または関節（膝、股関節など）の痛み"},
    {"Menstrual cramps or other problems with your periods", "经痛或其他月经问题", "月経痛、またはその他の月経に関する問題"},
    {"Headaches", "头痛", "頭痛"},
    {"Chest pain", "胸痛", "胸の痛み"},
    {"Dizziness", "头晕", "めまい"},
    {"Fainting spells", "昏厥", "失神発作"},
    {"Feeling your heart pound or race", "感觉心跳很重或很快", "心臓が強く、または速く打つ感じ"},
    {"Shortness of breath", "气短", "息切れ"},
    {"Pain or problems during sexual intercourse", "性交时疼痛或出现其他问题", "性交時の痛みや問題"},
    {"Constipation, loose bowels, or diarrhea", "便秘、稀便或腹泻", "便秘、軟便、または下痢"},
    {"Nausea, gas, or indigestion", "恶心、胀气或消化不良", "吐き気、ガス、または消化不良"},
    phq9[2], phq9[3]
};
constexpr Text bothered[] = {
    {"Not bothered at all", "完全不困扰", "まったく気にならない"},
    {"Bothered a little", "有一点困扰", "少し気になる"},
    {"Bothered a lot", "很困扰", "とても気になる"},
    {"Not applicable", "不适用", "該当しない"}
};
constexpr Text dass21[] = {
    {"I found it hard to wind down", "我发现自己很难平静下来", "気持ちを落ち着けるのが難しかった"},
    {"I was aware of dryness of my mouth", "我感到口干", "口の渇きを感じた"},
    {"I couldn’t seem to experience any positive feeling at all", "我似乎完全感受不到任何积极的情绪", "前向きな気持ちをまったく感じられないようだった"},
    {"I experienced breathing difficulty (e.g. excessively rapid breathing, breathlessness in the absence of physical exertion)",
     "我感到呼吸困难（例如没做体力活动也呼吸过快或气喘）", "呼吸が苦しかった（例：体を動かしていないのに呼吸が速すぎたり息が切れたりした）"},
    {"I found it difficult to work up the initiative to do things", "我发现自己很难主动做事", "自分から何かを始める気になるのが難しかった"},
    {"I tended to over-react to situations", "我往往对事情反应过度", "物事に過剰に反応しがちだった"},
    {"I experienced trembling (e.g. in the hands)", "我出现了颤抖（例如手抖）", "震えを感じた（例：手が震える）"},
    {"I felt that I was using a lot of nervous energy", "我觉得自己因紧张而消耗了很多精力", "神経を張りつめて多くのエネルギーを使っているように感じた"},
    {"I was worried about situations in which I might panic and make a fool of myself",
     "我担心在某些情况下自己会惊慌失措、当众出丑", "パニックになって恥をかきそうな状況を心配した"},
    {"I felt that I had nothing to look forward to", "我觉得没什么可期待的", "楽しみにできることが何もないと感じた"},
    {"I found myself getting agitated", "我发现自己变得焦躁起来", "気持ちが高ぶって落ち着かなくなった"},
    {"I found it difficult to relax", "我发现自己很难放松", "リラックスするのが難しかった"},
    {"I felt down-hearted and blue", "我感到沮丧和忧郁", "気落ちして憂うつだった"},
    {"I was intolerant of anything that kept me from getting on with what I was doing",
     "我难以忍受任何妨碍我继续手头事情的情况", "やっていることを妨げられると我慢できなかった"},
    {"I felt I was close to panic", "我感觉自己快要陷入恐慌", "もう少しでパニックになりそうだった"},
    {"I was unable to become enthusiastic about anything", "我无法对任何事提起热情", "何に対しても熱意がわかなかった"},
    {"I felt I wasn’t worth much as a person", "我觉得自己没什么价值", "自分には人としてあまり価値がないと感じた"},
    {"I felt that I was rather touchy", "我觉得自己很容易被惹恼", "自分はかなり気に障りやすくなっていると感じた"},
    {"I was aware of the action of my heart in the absence of physical exertion (e.g. sense of heart rate increase, heart missing a beat)",
     "即使没做体力活动，我也能感觉到心跳（例如心率加快或漏跳）", "体を動かしていないのに心臓の動きを感じた（例：脈が速くなる、脈が飛ぶ）"},
    {"I felt scared without any good reason", "我没有明显原因却感到害怕", "特に理由がないのに怖くなった"},
    {"I felt that life was meaningless", "我觉得生活没有意义", "生きることに意味がないと感じた"}
};
constexpr Text dass_options[] = {
    {"Did not apply to me at all", "完全不符合", "まったく当てはまらなかった"},
    {"Applied to me to some degree, or some of the time", "有一定程度符合，或有时如此", "ある程度、または時々当てはまった"},
    {"Applied to me to a considerable degree, or a good part of time", "相当符合，或相当多的时间如此", "かなりの程度、またはかなりの時間当てはまった"},
    {"Applied to me very much, or most of the time", "非常符合，或大部分时间如此", "非常によく、またはほとんどの時間当てはまった"}
};
constexpr Text pcl5[] = {
    {"Repeated, disturbing, and unwanted memories of the stressful experience?", "反复出现令人困扰、并不想要的应激事件回忆？", "つらい出来事について、望んでいないのに苦痛な記憶が繰り返し浮かんだこと"},
    {"Repeated, disturbing dreams of the stressful experience?", "反复做与应激事件有关、令人困扰的梦？", "つらい出来事について、苦痛な夢を繰り返し見たこと"},
    {"Suddenly feeling or acting as if the stressful experience were actually happening again (as if you were actually back there reliving it)?",
     "突然感觉或表现得好像应激事件正在再次发生（仿佛真的回到当时，再次经历它）？",
     "つらい出来事がまた実際に起きているかのように突然感じたり行動したりしたこと（その場に戻って再体験しているような感じ）"},
    {"Feeling very upset when something reminded you of the stressful experience?", "某些事物让你想起应激事件时，感到非常难过或不安？", "何かでつらい出来事を思い出し、ひどく動揺したこと"},
    {"Having strong physical reactions when something reminded you of the stressful experience (for example, heart pounding, trouble breathing, sweating)?",
     "某些事物让你想起应激事件时，出现强烈的身体反应（例如心跳加快、呼吸困难或出汗）？",
     "何かでつらい出来事を思い出したとき、強い身体反応が出たこと（例：動悸、息苦しさ、発汗）"},
    {"Avoiding memories, thoughts, or feelings related to the stressful experience?", "回避与应激事件有关的记忆、想法或感受？", "つらい出来事に関係する記憶、考え、感情を避けたこと"},
    {"Avoiding external reminders of the stressful experience (for example, people, places, conversations, activities, objects, or situations)?",
     "回避会让你想起应激事件的外部事物（例如人物、地点、谈话、活动、物品或情境）？",
     "つらい出来事を思い出させる外部のきっかけ（例：人、場所、会話、活動、物、状況）を避けたこと"},
    {"Trouble remembering important parts of the stressful experience?", "难以回想起应激事件的重要部分？", "つらい出来事の重要な部分を思い出すのが難しかったこと"},
    {"Having strong negative beliefs about yourself, other people, or the world (for example, having thoughts such as: I am bad, there is something seriously wrong with me, no one can be trusted, the world is completely dangerous)?",
     "对自己、他人或世界有强烈的负面看法（例如认为自己很坏、自己有严重问题、谁都不可信或世界处处危险）？",
     "自分、他人、または世界について強い否定的な考えがあったこと（例：自分は悪い、自分には重大な問題がある、誰も信じられない、世界は危険だらけだ）"},
    {"Blaming yourself or someone else for the stressful experience or what happened after it?", "为应激事件或之后发生的事责怪自己或他人？", "つらい出来事やその後に起きたことについて、自分や他人を責めたこと"},
    {"Having strong negative feelings such as fear, horror, anger, guilt, or shame?", "有恐惧、惊骇、愤怒、内疚或羞耻等强烈的负面情绪？", "恐怖、戦慄、怒り、罪悪感、恥などの強い否定的な感情があったこと"},
    {"Loss of interest in activities that you used to enjoy?", "对以前喜欢的活动失去兴趣？", "以前は楽しんでいた活動に興味を失ったこと"},
    {"Feeling distant or cut off from other people?", "感到与他人疏远或隔绝？", "他人から遠く離れている、または切り離されていると感じたこと"},
    {"Trouble experiencing positive feelings (for example, being unable to feel happiness or have loving feelings for people close to you)?",
     "难以体验积极感受（例如无法感到快乐，或对亲近的人感受不到爱意）？", "前向きな気持ちが湧きにくかったこと（例：幸せを感じられない、身近な人に愛情を感じられない）"},
    {"Irritable behavior, angry outbursts, or acting aggressively?", "表现得易怒、突然发怒或有攻击行为？", "いらいらした行動、怒りの爆発、攻撃的な振る舞いがあったこと"},
    {"Taking too many risks or doing things that could cause you harm?", "过度冒险，或做可能伤害自己的事情？", "危険を冒しすぎたり、自分を傷つけかねないことをしたりしたこと"},
    {"Being “superalert” or watchful or on guard?", "过度警觉、时刻留意或提防周围情况？", "過度に警戒し、周囲を見張るように気を張っていたこと"},
    {"Feeling jumpy or easily startled?", "感到紧张不安或容易受惊？", "びくびくしたり、すぐに驚いたりしたこと"},
    {"Having difficulty concentrating?", "难以集中注意力？", "集中することが難しかったこと"},
    {"Trouble falling or staying asleep?", "入睡困难或睡不安稳？", "寝つけない、または眠りを保てなかったこと"}
};
constexpr Text pcl_options[] = {
    {"Not at all", "完全没有", "まったくない"},
    {"A little bit", "有一点", "少し"},
    {"Moderately", "中等程度", "中程度"},
    {"Quite a bit", "相当严重", "かなり"},
    {"Extremely", "极其严重", "きわめて強い"}
};
constexpr Text psqi_components[] = {
    {"Subjective sleep quality", "主观睡眠质量", "主観的な睡眠の質"},
    {"Sleep latency", "入睡时间", "入眠時間"},
    {"Sleep duration", "睡眠时长", "睡眠時間"},
    {"Habitual sleep efficiency", "习惯性睡眠效率", "習慣的睡眠効率"},
    {"Sleep disturbances", "睡眠障碍", "睡眠の妨げ"},
    {"Use of sleeping medication", "睡眠药物使用", "睡眠薬の使用"},
    {"Daytime dysfunction", "日间功能障碍", "日中の機能障害"}
};
constexpr Text yes_no[] = {{"No", "否", "いいえ"}, {"Yes", "是", "はい"}};
constexpr Text mdq_impact[] = {
    {"No problem", "无问题", "問題なし"},
    {"Minor problem", "轻微问题", "軽い問題"},
    {"Moderate problem", "中等问题", "中程度の問題"},
    {"Serious problem", "严重问题", "重大な問題"}
};
constexpr Text asrs_choices[] = {
    {"Never", "从不", "まったくない"}, {"Rarely", "很少", "めったにない"}, {"Sometimes", "有时", "時々"},
    {"Often", "经常", "頻繁にある"}, {"Very often", "非常经常", "非常に頻繁にある"}
};
constexpr Text sds_choices[] = {
    {"A little of the time", "很少时候", "ほとんどない"}, {"Some of the time", "有时", "時々"},
    {"Good part of the time", "相当多的时候", "かなりの時間"}, {"Most of the time", "大部分时候", "ほとんどいつも"}
};
constexpr Text numbers[] = {{"0", "0", "0"}, {"1", "1", "1"}, {"2", "2", "2"}, {"3", "3", "3"}, {"4", "4", "4"}};
constexpr Text external_item = {
    "Find the corresponding item on the official form.",
    "请对照题本中相同编号的题目。",
    "正規の質問票で同じ番号の項目を参照してください。"
};
constexpr char phq_credit[] = "Robert L. Spitzer, Janet B.W. Williams, Kurt Kroenke et al. (Pfizer educational grant)";
constexpr char phq_manual[] = "https://www.phqscreeners.com/images/sites/g/files/g10016261/f/201412/instructions.pdf";
}

const std::vector<Scale> scales = {
    {ScaleId::phq9, "PHQ-9", {"Depressive symptoms", "抑郁症状", "抑うつ症状"}, last_two_weeks,
     "https://www.hiv.uw.edu/page/mental-health-screening/phq-9", phq_credit, Entry::questionnaire, 9, 4, phq9, frequency},
    {ScaleId::gad7, "GAD-7", {"Anxiety symptoms", "焦虑症状", "不安症状"}, last_two_weeks,
     "https://www.hiv.uw.edu/page/mental-health-screening/gad-7", phq_credit, Entry::questionnaire, 7, 4, gad7, frequency},
    {ScaleId::dass21, "DASS-21", {"Depression, anxiety and stress", "抑郁、焦虑与压力", "抑うつ・不安・ストレス"},
     {"Read each statement and select how much it applied to you over the past week. There are no right or wrong answers. Do not spend too much time on any statement.",
      "请阅读每项陈述，选择它在过去一周内符合你的程度。答案没有对错，不必在任何一题上花太多时间。",
      "各文を読み、この1週間にどの程度当てはまったかを選んでください。正解や不正解はありません。各項目に時間をかけすぎないでください。"},
     "https://www2.psy.unsw.edu.au/dass/", "S. H. Lovibond & P. F. Lovibond · DASS, UNSW", Entry::questionnaire, 21, 4, dass21, dass_options},
    {ScaleId::pcl5, "PCL-5", {"Post-traumatic stress symptoms", "创伤后应激症状", "心的外傷後ストレス症状"},
     {"Standard form, past month. Keep your most distressing event in mind. Indicate how much each problem bothered you during the past month.",
      "标准月度版。请想一想最令你困扰的事件，选择过去一个月内每项问题令你困扰的程度。",
      "標準版・過去1か月。最も苦痛だった出来事を念頭に置き、この1か月に各問題でどの程度悩んだかを選んでください。"},
     "https://www.ptsd.va.gov/professional/assessment/adult-sr/ptsd-checklist.asp",
     "Weathers et al. (2013) · VA National Center for PTSD", Entry::questionnaire, 20, 5, pcl5, pcl_options},
    {ScaleId::phq15, "PHQ-15", {"Physical symptom burden", "躯体症状负担", "身体症状の負担"},
     {"Scored from PHQ modules. Items 1–13 ask about the past 4 weeks. Items 14–15 use the PHQ depression module’s past 2 weeks.",
      "按 PHQ 模块计分。第 1–13 题回顾过去四周，第 14–15 题按抑郁模块回顾过去两周。",
      "PHQの各モジュールから算出します。項目1〜13は過去4週間、項目14〜15は抑うつモジュールの過去2週間について答えます。"},
     phq_manual, phq_credit, Entry::questionnaire, 15, 3, phq15, bothered},
    {ScaleId::sds, "SDS", {"Zung Self-Rating Depression Scale", "Zung 抑郁自评量表", "ツァン自己評価式抑うつ尺度"},
     {"Transfer the original frequency choices for items 1–20. ReliefMind applies reverse scoring and calculates the raw score and index.",
      "按原表顺序录入第 1–20 题的频率选项。程序会自动反向计分并计算原始分和指数。",
      "原版の項目1〜20の頻度を転記してください。逆転項目を処理し、粗点と指数を計算します。"},
     "https://doi.org/10.1001/archpsyc.1965.01720310065008", "William W. K. Zung (1965)", Entry::external, 20, 4, nullptr, sds_choices},
    {ScaleId::bdi2, "BDI-II", {"Beck Depression Inventory–II", "贝克抑郁量表第二版", "ベック抑うつ質問票 第2版"},
     {"Use the licensed Pearson form. Transfer the official numerical score for each of the 21 items (0–3).",
      "请使用取得授权的 Pearson 题本。录入 21 题各自在官方题本上的计分（0–3）。",
      "正規のPearson版を使用し、21項目それぞれの公式得点（0〜3）を入力してください。"},
     "https://www.pearsonassessments.com/en-us/Store/Professional-Assessments/Personality-%26-Biopsychosocial/Beck-Depression-Inventory-II/p/100000159",
     "Aaron T. Beck, Robert A. Steer & Gregory K. Brown · Pearson", Entry::external, 21, 4, nullptr, numbers},
    {ScaleId::scl90r, "SCL-90-R", {"Symptom Checklist–90–Revised", "90 项症状清单修订版", "90項目症状チェックリスト改訂版"},
     {"Use the licensed revised form. Transfer scores for all 90 items (0–4) to calculate the three raw global indices. Use the publisher’s manual for normed scores.",
      "使用取得授权的修订版题本。录入 90 题的分值（0–4），计算三个未经常模转换的总体指标。常模换算以出版方手册为准。",
      "正規の改訂版を使用してください。全90項目の値（0〜4）から全般指標を3つ算出します。標準化得点は出版社の手引きを参照してください。"},
     "https://www.pearsonassessments.com/en-us/Store/Professional-Assessments/Personality-%26-Biopsychosocial/Symptom-Checklist-90-Revised/p/100000645",
     "Leonard R. Derogatis · Pearson", Entry::external, 90, 5, nullptr, numbers},
    {ScaleId::mdq, "MDQ", {"Mood Disorder Questionnaire", "心境障碍问卷", "気分障害質問票"},
     {"Use the original MDQ. Transfer 13 symptom responses, whether several occurred together, and the impairment rating.",
      "使用 MDQ 原表，录入 13 项症状选项、是否有多项同期发生，以及功能受影响的程度。",
      "原版のMDQを使用し、13項目の回答、複数の症状が同時に起きたか、生活への支障を入力してください。"},
     "https://doi.org/10.1176/appi.ajp.157.11.1873", "Robert M. A. Hirschfeld et al. (2000)",
     Entry::external, 15, 2, nullptr, yes_no},
    {ScaleId::hcl32, "HCL-32", {"Hypomania Checklist", "轻躁狂症状清单", "軽躁症状チェックリスト"},
     {"Use the 32-item checklist from the original version. Transfer answers to the numbered symptom items. The result counts endorsed symptoms.",
      "使用原版的 32 项清单，按编号录入症状选项。结果显示选择「是」的题数。",
      "原版の32項目版を使用してください。番号順に入力し、「はい」の項目数を集計します。"},
     "https://doi.org/10.1016/j.jad.2005.05.011", "Jules Angst et al. (2005)", Entry::external, 32, 2, nullptr, yes_no},
    {ScaleId::ybocs, "Y-BOCS", {"Yale–Brown Obsessive Compulsive Scale", "耶鲁–布朗强迫量表", "イェール・ブラウン強迫尺度"},
     {"Transfer the 10 severity ratings (0–4) from the original clinician-administered Y-BOCS interview.",
      "请录入专业人员按原版 Y-BOCS 访谈给出的 10 项严重程度分值（0–4）。",
      "専門家が原版Y-BOCS面接で評価した10項目の重症度得点（0〜4）を入力してください。"},
     "https://doi.org/10.1001/archpsyc.1989.01810110048007", "Wayne K. Goodman et al. (1989)",
     Entry::external, 10, 5, nullptr, numbers},
    {ScaleId::psqi, "PSQI", {"Pittsburgh Sleep Quality Index", "匹兹堡睡眠质量指数", "ピッツバーグ睡眠質問票"},
     {"Calculate each of the seven components using the University of Pittsburgh instructions, then transfer the component scores (0–3).",
      "根据匹兹堡大学的计分指南计算七个成分，再录入各成分分值（0–3）。",
      "ピッツバーグ大学の採点手引きで7成分を計算してから、各成分の得点（0〜3）を入力してください。"},
     "https://www.sleep.pitt.edu/psqi", "Buysse et al. (1989) · University of Pittsburgh",
     Entry::external, 7, 4, psqi_components, numbers},
    {ScaleId::asrs, "ASRS-v1.1", {"Adult ADHD Self-Report Scale", "成人 ADHD 自评量表", "成人ADHD自己記入式尺度"},
     {"Use the v1.1 18-item Symptom Checklist. Transfer its responses in order. Part A gives the six-item screen; Part B has no official total.",
      "使用 v1.1 版 18 题症状清单，按顺序录入选项。A 部分按前六题筛查，B 部分没有官方总分。",
      "v1.1の18項目版を使用し、順番に回答を入力してください。A部の6項目でスクリーニングを行い、B部には公式の合計点がありません。"},
     "https://www.hcp.med.harvard.edu/ncs/asrs.php", "WHO & the Workgroup on Adult ADHD", Entry::external, 18, 5, nullptr, asrs_choices}
};

Prompt prompt(const Scale &scale, int item)
{
    if (item == scale.items) return {impact_question, impact_options, 4, last_two_weeks};
    Prompt p{scale.questions ? scale.questions[item] : external_item, scale.options, scale.choices, scale.instructions};
    if (scale.id == ScaleId::phq15) {
        if (item >= 13) return {p.text, frequency, 4, last_two_weeks};
        p.instruction = {"During the last 4 weeks, how much have you been bothered by the following problem?",
                         "过去四周内，下列问题对你的困扰有多大？",
                         "過去4週間に、次の問題でどの程度悩まされましたか。"};
        if (item == 3) p.choices = 4;
    }
    if (scale.id == ScaleId::mdq && item == 13)
        p.text = {"Did several endorsed symptoms occur during the same period? Select No if this item was not applicable.",
                  "选择「是」的症状中，是否有多项在同一时期出现？不适用时请选「否」。",
                  "「はい」の症状のうち、複数が同じ時期に起きましたか。該当しない場合は「いいえ」を選んでください。"};
    if (scale.id == ScaleId::mdq && item == 14)
        return {{"Select the impairment rating from the completed MDQ.", "请选择原表中所填的受影响程度。",
                 "記入済みMDQの生活への支障の程度を選択してください。"}, mdq_impact, 4, scale.instructions};
    return p;
}

} // namespace mind
