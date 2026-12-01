#pragma once

#include <cstddef>

namespace chat {
struct Emote {
    const wchar_t* command;
    const char* english;
    const char* chinese;
    const char* aliases = "";
};

// The original bridge addresses the first eleven entries by index.
inline constexpr size_t kOriginalEmoteCount = 11;
inline constexpr size_t kDefaultEmoteCount = 25;
inline constexpr Emote kEmotes[]{
    {L"/wave", "Wave", "挥手"},
    {L"/cheer", "Cheer", "欢呼"},
    {L"/bow", "Bow", "鞠躬"},
    {L"/laugh", "Laugh", "大笑"},
    {L"/dance", "Dance", "跳舞"},
    {L"/salute", "Salute", "敬礼"},
    {L"/point", "Point", "指向"},
    {L"/yes", "Nod", "点头"},
    {L"/no", "Shake head", "摇头"},
    {L"/shrug", "Shrug", "耸肩"},
    {L"/sit", "Sit", "坐下"},
    {L"/beckon", "Beckon", "招手"},
    {L"/cower", "Cower", "畏缩"},
    {L"/crossarms", "Cross arms", "抱臂"},
    {L"/cry", "Cry", "哭泣"},
    {L"/facepalm", "Facepalm", "扶额", "/upset"},
    {L"/kneel", "Kneel", "跪下"},
    {L"/ponder", "Ponder", "沉思"},
    {L"/rank", "Show PvP rank", "展示 PvP 等级"},
    {L"/sad", "Look sad", "难过"},
    {L"/sleep", "Sleep", "睡觉"},
    {L"/surprised", "Look surprised", "惊讶"},
    {L"/talk", "Talk", "说话"},
    {L"/thank", "Thank", "道谢", "/thanks /thx /ty"},
    {L"/threaten", "Threaten", "威胁"},
    // Unlockable emotes, ordered by English command.
    {L"/barbecue", "Barbecue", "烧烤", "/bbq /grill"},
    {L"/bless", "Bless", "祝福"},
    {L"/bloodstoneboogie", "Bloodstone Boogie", "血石摇摆舞", "/boogie"},
    {L"/blowkiss", "Blow a kiss", "飞吻"},
    {L"/breakdance", "Breakdance", "霹雳舞"},
    {L"/channel", "Channel fire", "引导火焰"},
    {L"/clap", "Clap", "鼓掌"},
    {L"/crabdance", "Crab dance", "螃蟹舞"},
    {L"/drink", "Drink", "喝饮料"},
    {L"/fingerguns", "Finger guns", "手指枪"},
    {L"/geargrind", "Gear Grind", "齿轮舞"},
    {L"/happydance", "Happy dance", "开心起舞"},
    {L"/heroic", "Heroic pose", "英雄姿势"},
    {L"/hiss", "Hiss", "嘶叫"},
    {L"/lean", "Lean", "倚靠"},
    {L"/magicjuggle", "Magic juggling", "魔法杂耍"},
    {L"/magictrick", "Magic trick", "变魔术"},
    {L"/masterpiece", "Masterpiece", "展示杰作"},
    {L"/paper", "Paper", "出布"},
    {L"/petalthrow", "Throw petals", "撒花瓣"},
    {L"/playdead", "Play dead", "装死"},
    {L"/posecover", "Cover pose", "封面姿势"},
    {L"/poseheart", "Heart pose", "比心"},
    {L"/posehigh", "High pose", "高位姿势"},
    {L"/poselow", "Low pose", "低位姿势"},
    {L"/posepeace", "Peace pose", "胜利手势"},
    {L"/posesassy", "Sassy pose", "俏皮姿势"},
    {L"/poseshy", "Shy pose", "害羞姿势"},
    {L"/posetwist", "Twist pose", "扭身姿势"},
    {L"/possessed", "Possessed", "被附身"},
    {L"/readbook", "Read a book", "读书"},
    {L"/rock", "Rock", "出石头"},
    {L"/rockout", "Rock out", "摇滚"},
    {L"/scissors", "Scissors", "出剪刀", "/scis"},
    {L"/serve", "Serve", "端上餐点"},
    {L"/shiver", "Shiver", "发抖"},
    {L"/shiverplus", "Shiver hard", "剧烈发抖"},
    {L"/shocked", "Look shocked", "震惊"},
    {L"/shuffle", "Inventory Shuffle", "背包曳步舞"},
    {L"/sipcoffee", "Sip coffee", "喝咖啡"},
    {L"/step", "Step", "踏步舞"},
    {L"/stretch", "Stretch", "伸懒腰"},
    {L"/thumbsdown", "Thumbs down", "拇指向下"},
    {L"/thumbsup", "Thumbs up", "点赞"},
    {L"/transform", "Transform", "变身"},
    {L"/unleash", "Unleash", "释放力量"},
};
}
