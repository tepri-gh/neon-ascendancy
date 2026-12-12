# Player needs

V starts at full Sleep, Hunger, and Thirst the first time a save uses the needs
system. Each meter shows the percentage of reserve remaining.

| Need | In-game time from full to empty | Refill | Stat affected |
| --- | ---: | --- | --- |
| Sleep | 24 hours | Sleep in an apartment bed | Stamina recovery |
| Hunger | 8 hours | Eat food | Out-of-combat health recovery |
| Thirst | 5 hours 20 minutes | Drink a non-alcoholic beverage | Maximum stamina |

All three reserves drain as the in-game clock advances. A 16-hour waking period
uses two food refills and three drink refills at the listed cadence and leaves
about 33% Sleep. Sleeping advances the clock for Hunger and Thirst, then
refills Sleep. A reserve at or above 75% grants a 10% bonus to its stat. At or
below 25% it applies a 10% penalty. The native buff and debuff bar displays the
active effects.

## Runtime and save ownership

`NeonAscendancy_PlayerNeedsSystem` stores the last settled `GameTime` and
three integer reserves measured in game seconds. Schema 2 preserves the
remaining percentages of schema 1 reserves when it updates their capacities.
Each save retains its own reserves and timestamp. A backwards clock change
re-anchors decay without restoring spent reserve. A save with a newer schema
is left intact and its needs are hidden.

The Ascendancy HUD timer queues a needs update every second. The time-skip
menu also queues an update after the vanilla clock advances. Both use the same
timestamp, so each elapsed second is charged once. A completed vanilla
`ConsumeAction` queues recovery according to the item's consumable record or
food and drink tags. The player's native `HousingStatusEffect.Rested` event
queues Sleep recovery when the bed scene finishes. Its spawn replay is
ignored. The needs system settles elapsed time before applying recovery. It
reconciles its unsaved status effects from the reserves through the native
status effect system. [TweakXL record format](https://github.com/psiberx/cp2077-tweak-xl/wiki/YAML-Tweaks)

`ReadPlayerNeeds` provides a read-only snapshot to the top-left gameplay HUD
and the Character Information card. The HUD follows the game HUD and health
bar settings and hides when a menu opens. My Overview shows the card for
freelance V and faction members.

## In-game checks

1. Load an existing Ascendancy save and open My Overview. Confirm all three
   needs begin full. Check both the freelance and faction layouts.
2. Skip six hours across midnight from full. Expect about 75% Sleep, 25% Hunger,
   and 0% Thirst. A 16-hour skip from full should leave 33% Sleep and empty
   Hunger and Thirst. Confirm the HUD is hidden in inventory, map, and pause
   menus.
3. Consume food, a soft drink, and alcohol. Check that food restores Hunger
   and the soft drink restores Thirst in inventory and through loot actions.
   Alcohol leaves both unchanged apart from elapsed time.
4. Sleep at V's H10 apartment and at a rentable apartment. Confirm that Sleep
   refills and Hunger and Thirst reflect the elapsed hours. Sleep again
   while the Rested buff is still active to exercise reapplication.
5. Confirm the native icons at high and low reserves, then verify each stat as
   its reserve changes. Check that the larger meters clear the native icons
   with the health bar visible. Save, change the needs, and reload to verify
   the saved reserves and effects return. Load a campaign save to confirm the
   needs HUD and effects are absent there.
