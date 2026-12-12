# Player needs

V starts at full Sleep, Hunger, and Thirst in a new or existing Ascendancy
save. Each meter shows the percentage of reserve remaining.

| Need | In-game hours from full to empty | Recovery |
| --- | ---: | --- |
| Sleep | 24 | Sleeping in an apartment bed refills the reserve. |
| Hunger | 16 | Eating food replenishes 50 percentage points. |
| Thirst | 12 | Drinking a non-alcoholic beverage replenishes 50 percentage points. |

All three reserves drain as the in-game clock advances, including ordinary
time skips. Sleeping advances the clock for Hunger and Thirst, then restores
Sleep. Every reserve at or below 25% contributes a 10% stamina regeneration
penalty. The maximum penalty is 30%.

## Runtime and save ownership

`NeonAscendancy_PlayerNeedsSystem` stores the last settled `GameTime` and
three integer reserves measured in game seconds. Schema 1 initializes them
on the first Ascendancy load or tick. Each save retains its own reserves and
timestamp. A backwards clock change re-anchors decay without restoring spent
reserve. A save with a newer schema is left intact and its needs are hidden.

The Ascendancy HUD timer queues a single needs update per second before its
menu check. A completed vanilla `ConsumeAction` queues recovery according to
the item's consumable record or food and drink tags. The player's native
`HousingStatusEffect.Rested` event queues Sleep recovery when the bed scene
finishes. Its spawn replay is ignored. The needs system settles elapsed time
before applying recovery. It owns a single transient stamina modifier and
rebuilds it from the saved reserves after load.

`ReadPlayerNeeds` provides a read-only snapshot to the top-left gameplay HUD
and the Character Information card. The HUD follows the game HUD and health
bar settings and hides when a menu opens. My Overview shows the card for
freelance V and faction members.

## In-game checks

1. Load an existing Ascendancy save and open My Overview. Confirm all three
   needs begin full. Check both the freelance and faction layouts.
2. Skip six hours from full. Expect about 75% Sleep, 63% Hunger, and 50%
   Thirst. Confirm the HUD is hidden in inventory, map, and pause menus.
3. Consume food, a soft drink, and alcohol. Check that food restores Hunger
   and the soft drink restores Thirst in inventory and through loot actions.
   Alcohol leaves both unchanged apart from elapsed time.
4. Sleep at V's H10 apartment and at a rentable apartment. Confirm that Sleep
   refills and Hunger and Thirst reflect the elapsed hours. Sleep again
   while the Rested buff is still active to exercise reapplication.
5. Let one, then several needs enter the amber range. Compare stamina
   regeneration before and after recovery. Save, change the needs, and reload
   to verify that the saved reserves and their penalty return. Load a campaign
   save to confirm the needs HUD and penalty are absent there.
