BeginPackage["MyNotebookOutlineMenu`"]

MyNotebookOutlineMenu::usage =
        "MyNotebookOutlineMenu 覆盖了 Wolfram Function Repository 中的 NotebookOutlineMenu。
	具体来说，将每个菜单项的背景色修正为透明（Transparent），而不是官方仓库版本中错误的白色。"

MyNotebookUISetup::usage = 
	"MyNotebookUISetup 用于配置标准笔记本界面，包括：
	- 一个用于隐藏或显示 Input（输入）单元的复选框
	- 一个弹出式大纲菜单，列出笔记本中的所有章节。"

(* ==================================================================================================== *)

Begin["`Private`"]

MyNotebookOutlineMenu // ClearAll;
MyNotebookOutlineMenu // Attributes = { HoldFirst };

MyNotebookOutlineMenu[ opts: OptionsPattern[ ActionMenu ] ] :=
    MyNotebookOutlineMenu[ InputNotebook[ ], opts ];

MyNotebookOutlineMenu[ nbo_, opts: OptionsPattern[ ActionMenu ] ] :=
    MyNotebookOutlineMenu[ nbo, "Notebook Outline", opts ];

MyNotebookOutlineMenu[ nbo_, label_, opts: OptionsPattern[ ActionMenu ] ] := 
    MyNotebookOutlineMenu[ nbo, label, Automatic, opts ];

MyNotebookOutlineMenu[ nbo_, label_, Automatic, opts: OptionsPattern[ ActionMenu ] ] := 
    MyNotebookOutlineMenu[
        nbo,
        label,
        Alternatives[
            "Title",
            "Subtitle",
            "Chapter",
            "Section",
            "Subsection",
            "Subsubsection"
        ],
        opts
    ];

MyNotebookOutlineMenu[ nbo_, label_, cellStyles_, opts: OptionsPattern[ ActionMenu ] ] := 
    DynamicModule[ { toOffset, makeActionMenuList, updateMenu, menu },
        
        toOffset[ { { n_? NumberQ, _ }, _ } ] := n;
        toOffset[ { n_? NumberQ, _ } ] := n;
        toOffset[ n_? NumberQ ] := n;
        toOffset[ ___ ] := Inherited;
        
        makeActionMenuList[ cells_ ] := 
            Module[ { offsets, offsetNums, max, min, rng, scaled, spacings, bg, styled },
                offsets = Subtract[
                    toOffset /@ CurrentValue[ cells, CellMargins ],
                    toOffset /@ CurrentValue[ cells, FontSize ]
                ];
                offsetNums = Select[ offsets, NumberQ ];
                max = Max[ offsetNums, 0 ];
                min = Min[ offsetNums, 100 ];
                rng = Replace[ max - min, Except[ _? Positive ] -> 1 ];
                scaled = Replace[ offsets, { n_? NumberQ :> (n - min)/rng, _ :> 1 }, { 1 } ];
                spacings = scaled /. MapIndexed[ #1 -> First @ #2 - 1 & , Union @ scaled ];
(* bg = CurrentValue[ nbo, Background ]; *)
                bg = Transparent;
                
                styled = Replace[
                    NotebookRead @ cells,
                    {
                        Cell[ a_String, b__String, c___? OptionQ ] :> 
                            Style[
                                a, 
                                b, 
                                FontSize :> CurrentValue[ "ControlsFontSize" ], 
                                c, 
                                Background -> bg 
                            ]
                        ,
                        Cell[ a_, b__String, c___? OptionQ ] :> 
                            RawBoxes @ Cell[ 
                                a, 
                                b, 
                                CellFrame -> None, 
                                FontSize :> CurrentValue[ "ControlsFontSize" ], 
                                c, 
                                Background -> bg 
                            ]
                    },
                    { 1 }
                ];

                Apply[
                    Function[
                        Row[ {
                            StringJoin @ ConstantArray[ " ", 4 * #2 ],
                            #1
                        } ] :> (
                        SelectionMove[
                            Notebooks @ #3,
                            After,
                            Notebook,
                            AutoScroll -> True
                        ];

                        SelectionMove[ #3, All, Cell, AutoScroll -> True ])
                    ],
                    Transpose @ { styled, spacings, cells },
                    { 1 }
                ]
            ];

        
        updateMenu[ ] := 
            If[ FailureQ @ Developer`NotebookInformation @ nbo,
                ActionMenu[ label, { }, Enabled -> False ],
                With[ { cells = Cells[ nbo, CellStyle -> cellStyles ] },
                    ActionMenu[ label, makeActionMenuList @ cells, opts ]
                ]
            ];

        menu = updateMenu[ ];
        EventHandler[ Dynamic @ menu, { "MouseEntered" :> (menu = updateMenu[ ]) } ]
    ];

(* ---------------------------------------------------------------------------------------------------- *)

(*
下面的重要组成部分包括：

- 第一块 DockedCells 配置用于在笔记本顶部创建一个复选框，
  并动态绑定到名为 "MyCellOpen" 的“隐藏变量”。
  （使用 TaggingRules 等机制是为了避免在系统和笔记本其余部分暴露全局变量。）

- 第二块配置描述了笔记本中各个单元（Cell）的显示方式。
  目标如下：
  - 初始状态保持一切正常显示
  - 将隐藏变量 "MyCellOpen" 初始化为 True
  - 对特殊类型的单元（Input 输入单元），将其 CellOpen 属性
    （即笔记本显示该单元为展开还是折叠）绑定到复选框控制的 "MyCellOpen" 变量；
    同时告知系统未展开的单元应完全隐藏（允许高度为 0），而不仅仅是“弱化显示”
  - 最后为控制这一切的停靠栏复选框设置浅蓝色背景，使其更醒目。
*)
MyNotebookUISetup[]:=
Module[ {nb = EvaluationNotebook[]},
SetOptions[nb,
 DockedCells -> {
   Cell[BoxData@RowBox[{
       CheckboxBox[
        Dynamic@CurrentValue[nb, {TaggingRules, "MyCellOpen"}]
        ], "Show Input"}],
    TextAlignment -> Right],
   Cell[BoxData@ToBoxes[
      MyNotebookOutlineMenu[nb]
   ]]
   },
 
 StyleDefinitions -> Notebook[{
    Cell[StyleData[StyleDefinitions -> "Default.nb"]],
    Cell[StyleData["Notebook"],
     TaggingRules -> {"MyCellOpen" -> True}],
    Cell[StyleData["Input"],
     CellOpen :> Dynamic@CurrentValue[nb, {TaggingRules, "MyCellOpen"}],
     CellElementSpacings -> {"CellMinHeight" -> 0, 
       "ClosedCellHeight" -> 0}],
    Cell[StyleData["DockedCell"],
     CellFrameMargins -> 0, Background -> LightBlue]}
   ]]
 ]
(* ---------------------------------------------------------------------------------------------------- *)

End[ ]

EndPackage[ ]

(*
SetDirectory[NotebookDirectory[]];
<< "MyNotebookOutlineMenu.m";
MyNotebookUISetup[];
*)