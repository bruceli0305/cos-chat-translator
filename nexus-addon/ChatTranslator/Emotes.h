#pragma once

#include <cstddef>

namespace chat {
struct Emote {
    const wchar_t* command;
    const char* english;
    const char* chinese;
    const char* russian;
    const char* aliases = "";
};

// The original bridge addresses the first eleven entries by index.
inline constexpr size_t kOriginalEmoteCount = 11;
inline constexpr size_t kDefaultEmoteCount = 25;
inline constexpr Emote kEmotes[]{
    {L"/wave", "Wave", "挥手", "Помахать"},
    {L"/cheer", "Cheer", "欢呼", "Ликовать"},
    {L"/bow", "Bow", "鞠躬", "Поклониться"},
    {L"/laugh", "Laugh", "大笑", "Рассмеяться"},
    {L"/dance", "Dance", "跳舞", "Танцевать"},
    {L"/salute", "Salute", "敬礼", "Отдать честь"},
    {L"/point", "Point", "指向", "Указать"},
    {L"/yes", "Nod", "点头", "Кивнуть"},
    {L"/no", "Shake head", "摇头", "Покачать головой"},
    {L"/shrug", "Shrug", "耸肩", "Пожать плечами"},
    {L"/sit", "Sit", "坐下", "Сесть"},
    {L"/beckon", "Beckon", "招手", "Поманить"},
    {L"/cower", "Cower", "畏缩", "Съёжиться"},
    {L"/crossarms", "Cross arms", "抱臂", "Скрестить руки"},
    {L"/cry", "Cry", "哭泣", "Заплакать"},
    {L"/facepalm", "Facepalm", "扶额", "Закрыть лицо ладонью", "/upset"},
    {L"/kneel", "Kneel", "跪下", "Встать на колено"},
    {L"/ponder", "Ponder", "沉思", "Задуматься"},
    {L"/rank", "Show PvP rank", "展示 PvP 等级", "Показать ранг PvP"},
    {L"/sad", "Look sad", "难过", "Погрустить"},
    {L"/sleep", "Sleep", "睡觉", "Спать"},
    {L"/surprised", "Look surprised", "惊讶", "Удивиться"},
    {L"/talk", "Talk", "说话", "Поговорить"},
    {L"/thank", "Thank", "道谢", "Поблагодарить", "/thanks /thx /ty"},
    {L"/threaten", "Threaten", "威胁", "Пригрозить"},
    // Unlockable emotes, ordered by English command.
    {L"/barbecue", "Barbecue", "烧烤", "Барбекю", "/bbq /grill"},
    {L"/bless", "Bless", "祝福", "Благословить"},
    {L"/bloodstoneboogie", "Bloodstone Boogie", "血石摇摆舞", "Буги кровавого камня", "/boogie"},
    {L"/blowkiss", "Blow a kiss", "飞吻", "Послать воздушный поцелуй"},
    {L"/breakdance", "Breakdance", "霹雳舞", "Брейк-данс"},
    {L"/channel", "Channel fire", "引导火焰", "Призвать огонь"},
    {L"/clap", "Clap", "鼓掌", "Хлопать"},
    {L"/crabdance", "Crab dance", "螃蟹舞", "Танец краба"},
    {L"/drink", "Drink", "喝饮料", "Выпить"},
    {L"/fingerguns", "Finger guns", "手指枪", "Пальцы-пистолеты"},
    {L"/geargrind", "Gear Grind", "齿轮舞", "Танец шестерёнок"},
    {L"/happydance", "Happy dance", "开心起舞", "Танец радости"},
    {L"/heroic", "Heroic pose", "英雄姿势", "Героическая поза"},
    {L"/hiss", "Hiss", "嘶叫", "Шипеть"},
    {L"/lean", "Lean", "倚靠", "Прислониться"},
    {L"/magicjuggle", "Magic juggling", "魔法杂耍", "Магическое жонглирование"},
    {L"/magictrick", "Magic trick", "变魔术", "Показать фокус"},
    {L"/masterpiece", "Masterpiece", "展示杰作", "Показать шедевр"},
    {L"/paper", "Paper", "出布", "Бумага"},
    {L"/petalthrow", "Throw petals", "撒花瓣", "Разбросать лепестки"},
    {L"/playdead", "Play dead", "装死", "Притвориться мёртвым"},
    {L"/posecover", "Cover pose", "封面姿势", "Поза для обложки"},
    {L"/poseheart", "Heart pose", "比心", "Сложить сердце руками"},
    {L"/posehigh", "High pose", "高位姿势", "Высокая поза"},
    {L"/poselow", "Low pose", "低位姿势", "Низкая поза"},
    {L"/posepeace", "Peace pose", "胜利手势", "Жест победы"},
    {L"/posesassy", "Sassy pose", "俏皮姿势", "Дерзкая поза"},
    {L"/poseshy", "Shy pose", "害羞姿势", "Застенчивая поза"},
    {L"/posetwist", "Twist pose", "扭身姿势", "Поза с поворотом"},
    {L"/possessed", "Possessed", "被附身", "Одержимость"},
    {L"/readbook", "Read a book", "读书", "Читать книгу"},
    {L"/rock", "Rock", "出石头", "Камень"},
    {L"/rockout", "Rock out", "摇滚", "Зажечь под рок"},
    {L"/scissors", "Scissors", "出剪刀", "Ножницы", "/scis"},
    {L"/serve", "Serve", "端上餐点", "Подать угощение"},
    {L"/shiver", "Shiver", "发抖", "Задрожать"},
    {L"/shiverplus", "Shiver hard", "剧烈发抖", "Сильно задрожать"},
    {L"/shocked", "Look shocked", "震惊", "Испытать потрясение"},
    {L"/shuffle", "Inventory Shuffle", "背包曳步舞", "Танец шаффл с рюкзаком"},
    {L"/sipcoffee", "Sip coffee", "喝咖啡", "Отпить кофе"},
    {L"/step", "Step", "踏步舞", "Танцевальный шаг"},
    {L"/stretch", "Stretch", "伸懒腰", "Потянуться"},
    {L"/thumbsdown", "Thumbs down", "拇指向下", "Большой палец вниз"},
    {L"/thumbsup", "Thumbs up", "点赞", "Большой палец вверх"},
    {L"/transform", "Transform", "变身", "Преобразиться"},
    {L"/unleash", "Unleash", "释放力量", "Высвободить силу"},
};
}
