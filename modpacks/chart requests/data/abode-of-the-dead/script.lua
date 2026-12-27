-- Abode of the Dead's script.lua from "JS Bambi Fansong Charts", for the
-- chart of issue #251 (Pulseforge Rewrite's "chart requests"): the opponent
-- floats as at the song's 505 BPM, also where the chart's spam is at
-- 1,000,000 and 10^12 BPM.
ogDadY = 0
function onCreatePost()
	ogDadY = getProperty('dad.y')
end

function onUpdate(elapsed)
	started = true
	songPos = getSongPosition()
	local currentBeat = (songPos/4000)*(505/120)
	doTweenY('opponentmove', 'dad', ogDadY - 100*math.sin((currentBeat*0.75)*math.pi), 0.05)
	if not mustHitSection then
		cameraSetTarget('dad')
	end
end