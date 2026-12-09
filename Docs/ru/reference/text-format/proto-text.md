---
title: Текст прототипов
document_id: generated-text-format-proto-text
locale: ru
generated: true
---

<!-- docs-translation: {"document_id":"generated-text-format-proto-text","locale":"ru","source_path":"Docs/en/reference/text-format/proto-text.md","source_sha256":"55e0596439a0dd7799f3b0dcb42640ab75299cef771af30636fdec553733ae10"} -->

# Текст прототипов

> Сгенерированный справочник. Не редактируйте его напрямую. Обновите `BuildTools/TextFormatInterface.json`, затем выполните `python BuildTools/docs_text_format.py --write`.

[Индекс](index.md) | [Синтаксис](syntax.md) | [Языки](languages.md) | [Текст прототипов](proto-text.md) | [Runtime](runtime.md) | [Проверка](validation.md) | [Канонический JSON](../../../generated/text-format.json) | [Руководство](../../how-to/content/text-and-localization.md)

Локализованный текст прототипа задаётся внутри любой допустимой секции прототипа:

```ini
[ProtoItem]
$Name = LaserRifle
$Text engl Name = Laser rifle
$Text engl Desc Short = Compact description
$Text russ Name = Localized name
```

Полный ключ состоит из текстового пакета типа, id прототипа, необязательного Key2 и необязательного Key3. Если язык опущен, выбирается первый настроенный элемент `BakeLanguages`.

Те же тексты могут лежать в любом исходном текстовом файле этого языка как типизированные записи: тип и id прототипа перед Key2 и Key3:

```text
# Game.engl.fotxt
Item LaserRifle Name = "Laser rifle"
Item LaserRifle Desc Short = "Compact description"
```

Типизированная запись, называющая прототип, который `Baking.ExcludeContent` исключает из сборки, не попадает ни в один пакет и не считается ошибкой, поэтому текст исключённого содержимого уходит из сборки вместе с ним; запись, называющая любой другой неизвестный прототип, приводит к ошибке запекания.

## Текстовые пакеты прототипов

`Baking.ProtoTextPacks` сопоставляет каждому типу прототипов его текстовый пакет в виде `Type:Pack`; несколько типов могут делить один пакет. Значения движка по умолчанию:

| Тип | Текстовый пакет |
| --- | --- |
| <code>Item</code> | <code>Items</code> |
| <code>Critter</code> | <code>Critters</code> |
| <code>Map</code> | <code>Maps</code> |
| <code>Location</code> | <code>Locations</code> |

| Стабильный ID | Правило | Требование | Причина | Источник |
| --- | --- | --- | --- | --- |
| <a id="entry-text-format-proto-syntax-712e1b0662"></a><code>text-format.proto.syntax</code> | Ключ текста прототипа | Текст прототипа использует $Text [Language] [Key2] [Key3] = Value и принимает не более четырёх токенов ключа вместе с $Text. | Id прототипа становится Key1, а необязательные последующие токены становятся Key2 и Key3. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-default-language-38c15ef84b"></a><code>text-format.proto.default-language</code> | Опущенный язык | Если токен языка опущен, поле $Text принадлежит первому элементу Baking.BakeLanguages. | С исходными текстовыми пакетами используется один упорядоченный контракт базового языка. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-escape-decoding-c7c388d194"></a><code>text-format.proto.escape-decoding</code> | Декодирование escape-последовательностей | Значения $Text прототипов проходят через StringEscaping::DecodeString до добавления в текстовый пакет. | Последовательности наподобие \n становятся настоящими символами новой строки в запечённом значении. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-inheritance-bf3c06135b"></a><code>text-format.proto.inheritance</code> | Унаследованный текст | Собственные тексты родителей, как из полей $Text, так и из типизированных исходных записей, рекурсивно применяются до собственных текстов потомка; собственный текст заменяет все унаследованные варианты того же языка, Key2 и Key3. | Потомок наследует отсутствующие точные текстовые ключи, а его собственный точный ключ заменяет унаследованное значение, каким бы источником ни были заданы оба. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-typed-entry-b8627db65e"></a><code>text-format.proto.typed-entry</code> | Типизированные записи прототипов | ProtoTextBaker читает каждый &lt;Pack&gt;.&lt;Language&gt;.fotxt своего ресурсного пакета. Запись Type Proto [Key2 [Key3]], первая часть ключа которой — тип из Baking.ProtoTextPacks, является собственным текстом прототипа Proto этого типа (после правил миграции) на языке файла, где бы ни лежал файл: Key2 и Key3 становятся подключами $Text, повтор ключа добавляет вариант, а запечённый ключ остаётся &#123;Pack&#125;&#123;Proto&#125;&#123;Key2&#125;&#123;Key3&#125;. | Текст прототипов может лежать в удобных для переводчиков текстовых файлах, а не в секциях прототипов, сохраняя runtime-ключ, наследование и выход $Text; префикс типа делает привязку независимой от имени файла. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-excluded-content-8be83d30e3"></a><code>text-format.proto.excluded-content</code> | Тексты исключённых прототипов | Перед запеканием MasterBaker собирает файлы, которые Baking.ExcludeContent исключает из каждого ресурсного пакета, по имени файла без расширения, и прототипы, которые объявляют их файлы Baking.ProtoFileExtensions, по типу (секция [Proto&lt;Type&gt;], иначе имя секции) и имени ($Name, иначе имя файла без расширения), в один ExcludedContent, общий для всех baker-ов. Типизированная запись прототипа, называющая прототип из этой коллекции, не попадает ни в один пакет и не считается ошибкой, независимо от того, запрашивает ли ресурсный пакет ProtoText. Время изменения самого нового исключённого файла участвует в проверках выходов TextBaker и ProtoTextBaker. | Текст может называть содержимое другого ресурсного пакета, поэтому решению нужно всё, что исключает вся сборка; текст прототипа, который исключает профиль, должен уйти вместе с ним, а изменение набора исключений должно перезапекать формируемые им тексты. | [Source/Tools/Baker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/Baker.cpp), [Source/Tools/ExcludedContent.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ExcludedContent.cpp), [Source/Tools/BakingContext.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/BakingContext.cpp), [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp), [Source/Tests/Test_TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_TextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-raw-unbound-2c7aabe023"></a><code>text-format.proto.raw-unbound</code> | Нетипизированные исходные записи | Нетипизированная запись исходного файла, чей пакет входит в пакеты Baking.ProtoTextPacks, попадает в этот пакет без изменений на языке файла; нетипизированные записи остальных файлов ProtoTextBaker пропускает. | Текстовые пакеты прототипов могут нести и вспомогательные ключи, а все остальные пакеты остаются за TextBaker. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-text-baker-delegation-ebdf6df21e"></a><code>text-format.proto.text-baker-delegation</code> | Передача пакетов от TextBaker | Когда один ресурсный пакет запрашивает и Text, и ProtoText, TextBaker пропускает исходные файлы пакетов Baking.ProtoTextPacks, которыми владеет ProtoTextBaker, и отбрасывает типизированные записи прототипов из всех остальных файлов; без ProtoText TextBaker запекает эти пакеты как обычные исходные пакеты, а типизированная запись прототипа приводит к ошибке запекания, если не называет исключённый прототип. | У каждого бинарного пакета ровно один писатель, а слияние с текстами прототипов происходит только там, где запекаются прототипы. | [Source/Tools/TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/TextBaker.cpp), [Source/Tests/Test_TextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_TextBaker.cpp) |
| <a id="entry-text-format-proto-raw-incremental-85c64a35f4"></a><code>text-format.proto.raw-incremental</code> | Повторное запекание исходных пакетов прототипов | Время изменения каждого исходного файла &lt;Pack&gt;.&lt;Language&gt;.fotxt ресурсного пакета участвует в проверке выходов ProtoText вместе со временем изменения самого нового исключённого файла, а для неподдерживаемого языка исходного файла выводится предупреждение, и файл пропускается. | Изменение одного лишь исходного текстового файла должно перезапекать текстовые пакеты прототипов, как и изменение прототипа. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-pack-routing-e03d4dcd20"></a><code>text-format.proto.pack-routing</code> | Маршрутизация текстовых пакетов прототипов | Baking.ProtoTextPacks сопоставляет каждому типу прототипов его текстовый пакет в виде Type:Pack, по умолчанию Item:Items, Critter:Critters, Map:Maps и Location:Locations; несколько типов могут делить один пакет, а фиксированные типы не дают текста прототипов. | Проект сам выбирает пакет каждого типа прототипов, включая собственные типы, без неявного запасного пакета. | [Source/Common/Settings.inc](https://github.com/cvet/fonline/blob/master/Source/Common/Settings.inc), [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp), [Source/Tests/Test_ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tests/Test_ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-complete-output-set-fafcdb598b"></a><code>text-format.proto.complete-output-set</code> | Полный набор выходов | ProtoTextBaker создаёт каждый пакет, названный в Baking.ProtoTextPacks, для каждого настроенного языка, включая пустые пакеты. | Форма бинарного выхода детерминирована для разных проектов и наборов языков. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-intersections-9cf6753839"></a><code>text-format.proto.intersections</code> | Межтиповые пересечения | Два исходника прототипов не могут создать один полный ключ в одном сгенерированном пакете и языке. | Пересечения считаются ошибками и прерывают запекание текста прототипов. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
| <a id="entry-text-format-proto-unsupported-language-b3301197c5"></a><code>text-format.proto.unsupported-language</code> | Неподдерживаемый язык прототипа | Для языка $Text, отсутствующего в Baking.BakeLanguages, выводится предупреждение, и поле пропускается. | Локализованный текст прототипов следует настроенному набору выходных языков. | [Source/Tools/ProtoTextBaker.cpp](https://github.com/cvet/fonline/blob/master/Source/Tools/ProtoTextBaker.cpp) |
