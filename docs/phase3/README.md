# Phase 3.1 · Diagnóstico local no Android

Abra ESC → Configurações → Runtime · Diagnóstico e toque em **Iniciar**. O seletor alterna entre 1, 5 e 10 Hz. **Exibir no jogo** fixa a última amostra sobre o gameplay, sem receber toque. **Voltar ao jogo** fecha o painel. **Pausar** conserva a última amostra. **Reiniciar** descarta o erro e a amostra anteriores.

## O que esta versão consegue medir

| Dado | Origem e interpretação |
|---|---|
| Build ID e versão | O loader lê os 32 bytes do cabeçalho do NSO main. A versão vem da tabela de builds reconhecidas do Enhanced. A correspondência do perfil exige os primeiros 16 bytes, mais restritiva que a chave comunitária de 8 bytes. |
| Sessão de execução | Entrada e saída de nnMain. Estar em nnMain também inclui menus e loadings. |
| Heap guest | Tamanho comprometido informado por GuestHeapRange, sob a trava do alocador. |
| Evidência ARM64 | Leitura de 12 instruções em torno de main+0x3BE784 na 1.0.3 ou main+0x2A3BE8 na 1.0.0. O relatório inclui as palavras na ordem de execução e o endereço inicial relativo ao módulo. |
| Candidato à origem de X0 | Somente se as duas instruções esperadas e um par ADRP/LDR imediatamente anterior coincidirem. A referência precisa caber em data/BSS. Um endereço no heap continua sendo hipótese. |
| Símbolos | Pesquisa única por sessão, limitada aos símbolos definidos relacionados ao jogador. Relata o total e até 12 nomes com offsets relativos. Builds sem esses símbolos podem retornar zero. |
| Métricas | Intervalo real entre inícios de amostras e duração em µs da chamada JNI com decodificação. O painel publica até cinco vezes por segundo. |
| Entidade, XYZ, rotação, HP atual/máximo | Sem cadeia de ponteiros do jogador confirmada na build alvo. A tabela de offsets de dados está vazia. |
| ID/estado/progresso/velocidade da animação, equipamentos ativos, corpo, buffs/debuffs e mapa | Sem layout validado nesta edição Switch. Cada campo aparece separadamente como indisponível. |

## Mapeamentos e hipóteses

O A56 reportou a edição base 1.0.0, ID 5A797A3A5DA6C4F3468CB7C84E4DDE63. Seu perfil usa o ponto da rotina de corrida documentado em kGrazeFixes para essa edição; as instruções em execução podem refletir os ajustes de FPS do Enhanced. O relatório inclui também o heap e os símbolos relacionados. A base comunitária repete o mesmo código de HP nas duas versões e a sua correspondência na 1.0.0 ainda precisa ser demonstrada.

A build prioritária ARM64 é DF3766A2BB651A3E (1.0.3, perfil DV do título 01004AB00A260000). O título provém da documentação do perfil. O leitor reconhece o executável pelo NSO realmente carregado. A outra edição 1.0.3 presente em runtime/hooks.cpp possui ID distinto e fica sem perfil.

O ponto de código de HP vem dos códigos comunitários dessa build. As instruções de carga reproduzidas pelos stubs sugerem que X0 conduz a um objeto. Não estabelecem que seja o jogador local, nem contêm a localização de HP atual ou máximo. O relatório discrimina uma assinatura divergente e conserva o trecho observado para análise. A função de movimento de main+0x29C874 documentada em runtime/hooks.cpp mede deslocamento para ajustar a corrida. A identidade da entidade e os eixos de seu transform ainda precisam de confirmação. Os offsets do Save Reader pertencem à serialização dos slots.

Referências de investigação: [códigos comunitários e contexto dos stubs](https://gbatemp.net/threads/cheat-codes-ams-and-sx-os-add-and-request.520293/page-3744), [base Switch por título](https://github.com/HamletDuFromage/switch-cheats-db/blob/master/cheats/01004AB00A260000.json), [arquitetura do loader](../../src/loader/module.h).

## Segurança e validação no aparelho

O leitor usa as regiões declaradas pelo loader e cópia via pread em /proc/self/mem aberto somente para leitura. Uma falha do kernel é registrada. Nenhum ponteiro candidato é desreferenciado. O leitor de campos escalares para perfis confirmados exige alinhamento, intervalo, floats finitos e releitura da raiz antes de publicar. Não conserva o ponteiro entre amostras. O worker para no background ou em pausa e verifica disponibilidade a 1 Hz antes de nnMain, sem acessar memória guest. O painel e o clipboard consomem o relatório da mesma amostra.

1. Copie um relatório no menu de título e outro com o personagem parado. Registre versão do APK, cenário e valor de HP mostrado no jogo.
2. Compare ao andar, girar, tomar dano, curar, trocar equipamento e realizar uma animação conhecida. Guarde os rótulos indisponíveis como resultado do teste.
3. Repita em morte, respawn, warp, novo personagem e após voltar do background. Confira se o relatório volta a atualizar e se nenhum toque é interceptado pelo overlay.
4. No A56, use a mesma área e preset para comparar frame time com o leitor pausado, ativo e ativo com overlay. Registre frequência escolhida, frequência observada e custo. Ainda não há medição física de FPS, bateria ou estabilidade desta versão.

Para promover um campo na 3.2, documentar o caminho completo, tipo, semântica e comportamento em duas sessões independentes. Os testes host exercitam limites, decodificação ARM64, build incompatível, módulo truncado e fim de sessão. Não substituem a validação do jogo.
