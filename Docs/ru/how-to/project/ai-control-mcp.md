---
layout: default
title: Управление игрой через MCP-адаптер AiControl (выведен из эксплуатации)
locale: ru
document_id: project-ai-control-mcp
permalink: /Docs/ru/how-to/project/ai-control-mcp.html
---
> Legacy route.

# Управление игрой через MCP-адаптер AiControl (выведен из эксплуатации)

Слушатель AiControl клиента и его протокол заменены интерфейсом агентов движка, который несёт каждая включённая сборкой роль приложения. Адаптер `ai_control_mcp` заменён [MCP gateway агентов](agent-mcp.md) ([English](../../../en/how-to/project/agent-mcp.md)) `BuildTools/agent_mcp`, который создаёт по одному MCP tool на каждый tool приложения и запускает каждую роль приложения.
