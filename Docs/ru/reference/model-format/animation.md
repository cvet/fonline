---
title: Директивы анимации моделей
document_id: generated-model-format-animation
locale: ru
generated: true
---

<!-- docs-translation: {"document_id":"generated-model-format-animation","locale":"ru","source_path":"Docs/en/reference/model-format/animation.md","source_sha256":"9255abbbb3f6e5df6530f6508969352f81500eba93deb8abadd695067b0fc33e"} -->

# Директивы анимации моделей

> Сгенерированный справочник. Не редактируйте напрямую. Обновите `BuildTools/ModelFormatInterface.json`, затем запустите `python BuildTools/docs_model_format.py --write`.

[Индекс](index.md) | [Синтаксис](syntax.md) | [Токены](tokens.md) | [Композиция](composition.md) | [Ресурсы](assets.md) | [Анимация](animation.md) | [Валидация](validation.md) | [Каноническая JSON-модель](../../../generated/model-format.json) | [Руководство](../../how-to/content/model-format.md)

Здесь перечислены directives `.fo3d`, участвующие в выборе анимации и композиции позы движения. Effective durations, materialization aliases и script lookup описаны в [Model Animation](../../how-to/content/model-animation.md).

| Directive | Синтаксис | Контракт авторинга | Runtime-эффект |
| --- | --- | --- | --- |
| <code>Anim</code> | <code>Anim &lt;state&gt; &lt;action&gt; &lt;ModelFile&#124;animation-mesh&gt; &lt;clip&#124;~clip&#124;Base&gt;</code> | Сопоставляет state/action pair с source clip. ModelFile выбирает primary source, ~ обращает playback, Base выбирает первый clip до runtime-rig conversion. | Регистрируется первая declaration пары; model-specific lookup и substitutions описаны в ModelAnimation.md. |
| <code>AnimSpeed</code> | <code>AnimSpeed &lt;state&gt; &lt;action&gt; &lt;positive-float&gt;</code> | Задаёт authored playback speed mapped pair. | Speed умножает runtime playback и делит common effective duration. |
| <code>AllowAnimationGeometry</code> | <code>AllowAnimationGeometry &lt;external-animation-file&gt;</code> | Временно разрешает drawable geometry в точном внешнем source Anim, пока source исправляется. Path разрешается от final concrete description. | Только validation, без serialization. Duplicate, unselected, duplicate-resolved и stale exceptions останавливают bake; удалите строку с исправлением export. |
| <code>AnimLayerValue</code> | <code>AnimLayerValue &lt;state&gt; &lt;action&gt; &lt;layer&gt; &lt;value&gt;</code> | Переопределяет layer value при запросе точной authored state/action pair. | Override применяется до redundant-call detection и model composition. |
| <code>FastTransitionBone</code> | <code>FastTransitionBone &lt;bone&gt;</code> | Помечает base-model bone для immediate transition reset, когда новый child использует её как Link. | Следующий body-animation track сбрасывает transition state attachment bone. |
| <code>StateAnimEqual</code> | <code>StateAnimEqual &lt;from-state&gt; &lt;to-state&gt;</code> | Определяет одношаговый state-animation alias. | Alias применяется один раз до exact lookup и имеет приоритет над exact source-key entry. |
| <code>ActionAnimEqual</code> | <code>ActionAnimEqual &lt;from-action&gt; &lt;to-action&gt;</code> | Определяет одношаговый action-animation alias. | Alias применяется один раз до exact lookup и имеет приоритет над exact source-key entry. |
| <code>DisableAnimationInterpolation</code> | <code>DisableAnimationInterpolation</code> | Отключает keyframe interpolation model animation controller. | Registered controller выполняет sampling без interpolation. |
| <code>DisableBackwardAnim</code> | <code>DisableBackwardAnim</code> | Выбирает контекст движения вперёд вместо движения назад. | Движение использует контекст движения вперёд, а SetMoveDir также выравнивает направление взгляда; идентификаторы анимаций выбирает проект. |
| <code>RotationBone</code> | <code>RotationBone &lt;bone&gt; &lt;share&gt;</code> | Поворачивает проверенную кость на долю из (0, 1] угла между направлениями взгляда и движения и включает movement overlay controller; для нескольких костей повторите директиву. | Look/move directions могут различаться; каждая rotation bone берёт свою долю вокруг оси X родительского сустава. Movement overlay задаёт позу костей, которые не несёт ни одна rotation bone, и события клипов этих костей приходят от него. |
| <code>IkChain</code> | <code>IkChain &lt;name&gt; &lt;start-bone&gt; &lt;mid-bone&gt; &lt;end-bone&gt;</code> | Объявляет именованную двухкостную конечность модели: end bone спускается от mid bone, а mid bone — от start bone. | Когда модель посажена на seat, владелец которого объявил SeatIk для этого имени цепочки, конечность сгибается two-bone IK так, что начало end bone приходит в целевую кость; плоскость сгиба следует оценённой позе. Непосаженные модели объявление игнорируют. |
| <code>DrivenBone</code> | <code>DrivenBone &lt;bone&gt; &lt;X&#124;Y&#124;Z&#124;-X&#124;-Y&#124;-Z&gt; &lt;max-degrees&gt;</code> | Позволяет скриптам поворачивать кость вокруг её собственной оси в пределах (0, 180] градусов; кость не может быть одновременно rotation bone и driven bone, а вместе тех и других в модели не больше восьми. | Перед каждой позой, продвигающей время, клиент запрашивает у Game.OnCritterAnimationDrivenBone угол каждой driven bone модели существа и накладывает его поверх текущего клипа в пространстве сустава. Без обработчика кость остаётся в позе клипа. |

## Отделение от 2D root motion

Эти directives управляют 3D skeletal clips и model composition. Offsets `Motion` и выбор кадров по направлению движения принадлежат [Sprite Root Motion](../../how-to/content/sprite-root-motion.md).
