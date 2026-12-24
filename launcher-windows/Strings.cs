using System.Collections.Generic;
using System.Globalization;

namespace KytyLauncher {

enum UiLanguage { English, Chinese, Russian }

// The launcher's texts in its own language, not the console language the game is told: the window's in Texts.cs; here those
// of its dialogs and some it shares with the emulator's modes. A key missing in a language shows the English text.
static partial class Strings {
	public static UiLanguage Language = UiLanguage.English;

	public static UiLanguage SystemLanguage() {
		var name = CultureInfo.CurrentUICulture.Name;
		if (name.StartsWith("zh", System.StringComparison.OrdinalIgnoreCase)) return UiLanguage.Chinese;
		if (name.StartsWith("ru", System.StringComparison.OrdinalIgnoreCase)) return UiLanguage.Russian;
		return UiLanguage.English;
	}

	// The language a settings file names (ui_language), Windows' own for none.
	public static UiLanguage Named(string saved) {
		return saved == "zh" ? UiLanguage.Chinese : saved == "ru" ? UiLanguage.Russian : saved == "en" ? UiLanguage.English : SystemLanguage();
	}

	// "a (b)", in the language's own brackets.
	public static string Paren(string a, string b) {
		return Language == UiLanguage.Chinese ? a + "（" + b + "）" : a + " (" + b + ")";
	}

	public static string T(string key) {
		string text = FromTable(key);
		if (text != null) return text;
		if (Language == UiLanguage.Russian && Russian.TryGetValue(key, out text)) return text;
		if (Language == UiLanguage.Chinese && Chinese.TryGetValue(key, out text)) return text;
		return English.TryGetValue(key, out text) ? text : key;
	}

	public static string F(string key, params object[] values) {
		return string.Format(CultureInfo.CurrentCulture, T(key), values);
	}

	// The PS5's console languages in its order (run-windows.ps1 -Language takes the index), as the KytyPS5 launcher names them.
	public static readonly string[] ConsoleLanguagesEnglish = {
		"Japanese", "English (United States)", "French (France)", "Spanish (Spain)", "German", "Italian", "Dutch",
		"Portuguese (Portugal)", "Russian", "Korean", "Chinese (Traditional)", "Chinese (Simplified)", "Finnish", "Swedish",
		"Danish", "Norwegian", "Polish", "Portuguese (Brazil)", "English (United Kingdom)", "Turkish", "Spanish (Latin America)",
		"Arabic", "French (Canada)", "Czech", "Hungarian", "Greek", "Romanian", "Thai", "Vietnamese", "Indonesian" };
	static readonly string[] ConsoleLanguagesChinese = {
		"日语", "英语（美国）", "法语（法国）", "西班牙语（西班牙）", "德语", "意大利语", "荷兰语",
		"葡萄牙语（葡萄牙）", "俄语", "韩语", "中文（繁体）", "中文（简体）", "芬兰语", "瑞典语",
		"丹麦语", "挪威语", "波兰语", "葡萄牙语（巴西）", "英语（英国）", "土耳其语", "西班牙语（拉丁美洲）",
		"阿拉伯语", "法语（加拿大）", "捷克语", "匈牙利语", "希腊语", "罗马尼亚语", "泰语", "越南语", "印尼语" };
	static readonly string[] ConsoleLanguagesRussian = {
		"Японский", "Английский (США)", "Французский (Франция)", "Испанский (Испания)", "Немецкий",
		"Итальянский", "Нидерландский", "Португальский (Португалия)", "Русский", "Корейский",
		"Китайский (традиционный)", "Китайский (упрощённый)", "Финский", "Шведский", "Датский",
		"Норвежский", "Польский", "Португальский (Бразилия)", "Английский (Великобритания)", "Турецкий",
		"Испанский (Латинская Америка)", "Арабский", "Французский (Канада)", "Чешский", "Венгерский",
		"Греческий", "Румынский", "Тайский", "Вьетнамский", "Индонезийский" };
	public static string[] ConsoleLanguages { get { return Language == UiLanguage.Chinese ? ConsoleLanguagesChinese : Language == UiLanguage.Russian ? ConsoleLanguagesRussian : ConsoleLanguagesEnglish; } }

	static readonly Dictionary<string, string> English = new Dictionary<string, string> {
		{"keyboardcontrols.heldBoundAlone", "{0} is bound to {1} on its own, so it cannot be held for a combo."},
		{"keyboardcontrols.boundAloneIsHeld", "{0} is held for {1}'s combo, so it cannot be bound on its own."},
		{"keyboardcontrols.samePair", "{0} already has {1} and {2} as a combo."},
		{"keyboardcontrols.validate", "{0}: {1} Edit keyboard controls to change one of them."},
		{"keyboardcontrols.unsupportedBinding", "Unsupported binding for {0}. Edit keyboard controls to choose a supported key."},
		{"keyboardcontrols.duplicateBinding", "Duplicate binding: {0}. Edit keyboard controls to give each action its own input."},
		{"keyboardcontrols.sensitivity", "Mouse sensitivity must be blank or a number from 0.1 to 5."},
		{"keyboardcontrols.reservedKey", "Unsupported key. F7, F8, F11, Pause, Alt+Enter and Alt+F4 are reserved for the emulator."},

		{"render.native", "native 4K"},

		{"fsr.native", "Native AA"},

		{"sharpen.low", "Low"}, {"sharpen.medium", "Medium"}, {"sharpen.high", "High"},

		{"dlss.dlaa", "DLAA"}, {"dlss.ultraquality", "Ultra Quality"}, {"dlss.quality", "Quality"}, {"dlss.balanced", "Balanced"}, {"dlss.performance", "Performance"}, {"dlss.ultra", "Ultra Performance"},

		{"audiooutput.tv", "TV"}, {"audiooutput.headphones", "Headphones"},
		{"audiooutput.amplifier", "AV amplifier"}, {"audiooutput.soundbar", "Soundbar"},

		{"cheats.count", "{0} of {1} on"}, {"cheats.noFile", "No cheat file for this game"}, {"cheats.noGame", "Choose the game first"},

		{"duration.minutes", "about {0} minutes"}, {"duration.hours", "about {0:0.0} hours"},

		{"credit", "Settings follow the KytyPS5 launcher (src/launcher) by the KytyPS5 developers."},

		{"dialog.game", "The game folder (eboot.bin, sce_sys)"},
		{"dialog.zar", "The game folder packed into a ZArchive"},
		{"dialog.streamline", "The unpacked NVIDIA Streamline SDK, or its bin\\x64 folder"},
		{"dialog.streamlineBad", "No sl.interposer.dll signed by NVIDIA in that folder or its bin\\x64.\nDownload the Streamline SDK from https://github.com/NVIDIA-RTX/Streamline/releases and choose the unpacked folder."},
		{"cheatsWindow", "Cheats - {0}"}, {"cheats.all", "Select all"}, {"cheats.none", "Select none"},
		{"ok", "OK"}, {"cancel", "Cancel"},
		{"cheats.unreadable", "The cheat file cannot be read:\n{0}\n\n{1}"}, {"cheats.empty", "That file holds no cheats:\n{0}"},
		{"cheats.changed", "The cheat file changed while the window was open; nothing was written."},
		{"cheats.countChanged", "The number of cheats does not match; nothing was written."},
		{"cheats.verifyFailed", "The write could not be verified; the backup was put back."},
		{"error.title", "KytyPS5 launcher"},
		{"error.start", "Could not start:\n{0}"},
	};

	static readonly Dictionary<string, string> Chinese = new Dictionary<string, string> {
		{"keyboardcontrols.heldBoundAlone", "{0} 已单独绑定到 {1}，不能再作为组合键中按住的输入。"},
		{"keyboardcontrols.boundAloneIsHeld", "{0} 是 {1} 的组合键中按住的输入，不能再单独绑定。"},
		{"keyboardcontrols.samePair", "{1} 与 {2} 的组合键已绑定到 {0}。"},
		{"keyboardcontrols.validate", "{0}：{1}请在键盘控制中修改其中一项。"},
		{"keyboardcontrols.unsupportedBinding", "{0} 的键位不受支持。请在键盘控制中选择受支持的按键。"},
		{"keyboardcontrols.duplicateBinding", "键位重复：{0}。请在键盘控制中为每个动作分配各自的输入。"},
		{"keyboardcontrols.sensitivity", "鼠标灵敏度须留空或为 0.1 到 5 之间的数字。"},
		{"keyboardcontrols.reservedKey", "不支持的按键。F7、F8、F11、Pause、Alt+Enter 和 Alt+F4 为模拟器保留。"},

		{"render.native", "原生 4K"},

		{"fsr.native", "原生抗锯齿"},

		{"sharpen.low", "低"}, {"sharpen.medium", "中"}, {"sharpen.high", "高"},

		{"dlss.dlaa", "DLAA"}, {"dlss.ultraquality", "超级质量"}, {"dlss.quality", "质量"}, {"dlss.balanced", "平衡"}, {"dlss.performance", "性能"}, {"dlss.ultra", "超级性能"},

		{"audiooutput.tv", "电视"}, {"audiooutput.headphones", "耳机"},
		{"audiooutput.amplifier", "AV 功放"}, {"audiooutput.soundbar", "条形音箱"},

		{"cheats.count", "已开启 {0}/{1} 项"}, {"cheats.noFile", "本游戏没有作弊文件"}, {"cheats.noGame", "请先选择游戏"},

		{"duration.minutes", "约 {0} 分钟"}, {"duration.hours", "约 {0:0.0} 小时"},

		{"credit", "设置项沿用 KytyPS5 开发者的 KytyPS5 启动器（src/launcher）。"},

		{"dialog.game", "游戏文件夹（eboot.bin、sce_sys）"},
		{"dialog.zar", "打包为 ZArchive 的游戏文件夹"},
		{"dialog.streamline", "解压后的 NVIDIA Streamline SDK 文件夹，或其 bin\\x64 文件夹"},
		{"dialog.streamlineBad", "该文件夹及其 bin\\x64 中没有 NVIDIA 签名的 sl.interposer.dll。\n请从 https://github.com/NVIDIA-RTX/Streamline/releases 下载 Streamline SDK，并选择解压后的文件夹。"},
		{"cheatsWindow", "作弊 - {0}"}, {"cheats.all", "全选"}, {"cheats.none", "全不选"},
		{"ok", "确定"}, {"cancel", "取消"},
		{"cheats.unreadable", "无法读取作弊文件：\n{0}\n\n{1}"}, {"cheats.empty", "该文件中没有作弊项：\n{0}"},
		{"cheats.changed", "窗口打开期间作弊文件被修改，未写入任何内容。"},
		{"cheats.countChanged", "作弊项数量不一致，未写入任何内容。"},
		{"cheats.verifyFailed", "写入后校验失败，已恢复备份。"},
		{"error.title", "KytyPS5 启动器"},
		{"error.start", "无法启动：\n{0}"},
	};

	// Russian translation of the launcher UI by @rigeri1.
	static readonly Dictionary<string, string> Russian = new Dictionary<string, string> {
		{"keyboardcontrols.heldBoundAlone", "{0} уже привязана к {1} отдельно, поэтому её нельзя удерживать для комбинации."},
		{"keyboardcontrols.boundAloneIsHeld", "{0} удерживается для комбинации {1}, поэтому её нельзя привязать отдельно."},
		{"keyboardcontrols.samePair", "У {0} уже есть комбинация {1} и {2}."},
		{"keyboardcontrols.validate", "{0}: {1} Измените одну из них в настройках управления."},
		{"keyboardcontrols.unsupportedBinding", "Неподдерживаемая привязка для {0}. Выберите поддерживаемую клавишу в настройках управления."},
		{"keyboardcontrols.duplicateBinding", "Дублирующаяся привязка: {0}. Назначьте каждому действию свою клавишу в настройках управления."},
		{"keyboardcontrols.sensitivity", "Чувствительность мыши: пусто или число от 0.1 до 5."},
		{"keyboardcontrols.reservedKey", "Неподдерживаемая клавиша. F7, F8, F11, Pause, Alt+Enter и Alt+F4 зарезервированы эмулятором."},

		{"render.native", "нативный 4K"},

		{"fsr.native", "Native AA"},

		{"sharpen.low", "Низкая"},
		{"sharpen.medium", "Средняя"},
		{"sharpen.high", "Высокая"},

		{"dlss.dlaa", "DLAA"},
		{"dlss.ultraquality", "Ultra Quality"},
		{"dlss.quality", "Quality"},
		{"dlss.balanced", "Balanced"},
		{"dlss.performance", "Performance"},
		{"dlss.ultra", "Ultra Performance"},

		{"audiooutput.tv", "Телевизор"},
		{"audiooutput.headphones", "Наушники"},
		{"audiooutput.amplifier", "AV-усилитель"},
		{"audiooutput.soundbar", "Саундбар"},

		{"cheats.count", "включено {0} из {1}"},
		{"cheats.noFile", "Нет файла читов для этой игры"},
		{"cheats.noGame", "Сначала выберите игру"},

		{"duration.minutes", "около {0} минут"},
		{"duration.hours", "около {0:0.0} часов"},

		{"credit", "Настройки следуют лаунчеру KytyPS5 (src/launcher) от разработчиков KytyPS5."},

		{"dialog.game", "Папка игры (eboot.bin, sce_sys)"},
		{"dialog.zar", "Папка игры, упакованная в ZArchive"},
		{"dialog.streamline", "Распакованный NVIDIA Streamline SDK или его папка bin\\x64"},
		{"dialog.streamlineBad", "В этой папке и её bin\\x64 нет подписанной NVIDIA sl.interposer.dll.\nСкачайте Streamline SDK с https://github.com/NVIDIA-RTX/Streamline/releases и выберите распакованную папку."},
		{"cheatsWindow", "Читы - {0}"},
		{"cheats.all", "Выбрать все"},
		{"cheats.none", "Снять выбор"},
		{"ok", "ОК"},
		{"cancel", "Отмена"},
		{"cheats.unreadable", "Файл читов не удаётся прочитать:\n{0}\n\n{1}"},
		{"cheats.empty", "В этом файле нет читов:\n{0}"},
		{"cheats.changed", "Файл читов изменился, пока окно было открыто; ничего не записано."},
		{"cheats.countChanged", "Количество читов не совпадает; ничего не записано."},
		{"cheats.verifyFailed", "Запись не удалось проверить; резервная копия возвращена на место."},
		{"error.title", "Лаунчер KytyPS5"},
		{"error.start", "Не удалось запустить:\n{0}"},
	};
}

}
