-- Abode of the Dead's fadeEvents.lua from "JS Bambi Fansong Charts", for the
-- chart of issue #251 (Pulseforge Rewrite's "chart requests"): its spam plays
-- at 1,000,000 BPM (1:00.832 to 1:46.455) and 10^12 BPM (3:02.495 to
-- 3:32.911), so from 1:00.832 the steps the game counts are no longer the
-- song's at 505 BPM. Each step below is the song's at 505 BPM, taken when the
-- song reaches its time (step x 15000 / 505 ms), and the fades last what they
-- last at 505 BPM: the song looks as it does in "JS Bambi Fansong Charts".
local songBpm = 505
local lastPos = -math.huge

local function stepReached(step)
	local at = step * 15000 / songBpm
	return lastPos < at and getSongPosition() >= at
end

function onCreatePost()
	makeLuaSprite('flash', '', 0, 0);
	makeGraphic('flash', 1280, 720, '000000')
	addLuaSprite('flash', true);
	setLuaSpriteScrollFactor('flash', 0, 0)
	setProperty('flash.scale.x', 2)
	setProperty('flash.scale.y', 2)
	setProperty('flash.alpha', 1)
	setObjectCamera('flash', 'camOther')

	makeLuaSprite('MetalPipe', 'metalpipe', 0, 0);
	addLuaSprite('MetalPipe', true);
	setLuaSpriteScrollFactor('MetalPipe', 0, 0)
	scaleObject('MetalPipe', 0.44, 0.44)
	setProperty('MetalPipe.alpha', 0)
	setObjectCamera('MetalPipe', 'camOther')

	makeLuaText('Credits', "Abode of the Dead\n\nSong by Null_y34r\n\nChart by Jordan Santiago\n\nOpponent Sprites by thebambob", 1250, 0, 720)
	setTextAlignment('Credits', 'Center')
	addLuaText('Credits')
	setTextSize('Credits', 40)
	setObjectCamera('Credits', 'camOther')
	setTextBorder('Credits', 3, '000000')
	setProperty('ytWatermark.alpha', 0)
	setProperty('dad.alpha', 0)
end

function onSongStart()
	doTweenAlpha('flashOut', 'flash', 0, (240/songBpm) * 64, 'linear')
end

local function stepHits()
	if stepReached(1024) then
		cameraFlash('camOther', 'ffffff', 0.7)
		setProperty('dad.alpha', 1)
		doTweenY('creditTween', 'Credits', 270, (480/songBpm), 'expoOut')
	end
	if stepReached(1152) then
		doTweenY('creditTween', 'Credits', -420, (480/songBpm), 'expoIn')
		doTweenAlpha('ytWatermarkIn', 'ytWatermark', 0.5, (480/songBpm), 'linear')
	end
	if stepReached(2032) or stepReached(3568) then
		doTweenAlpha('fade1', 'flash', 1, (240/songBpm), 'linear')
	end
	if stepReached(2048) then
		doTweenAlpha('fade2', 'flash', 0, (240/songBpm) * 4, 'linear')
	end
	if stepReached(3584) then
		doTweenAlpha('fade3', 'flash', 0, (240/songBpm) * 2, 'linear')
	end
	if stepReached(3936) then
		setProperty('MetalPipe.alpha', 1)
	end
	if stepReached(3944) then
		setProperty('MetalPipe.alpha', 0)
	end
	if stepReached(6144) then
		cameraFlash('camOther', 'ffffff', 0.7)
		addBloomEffect('camHUD', 0.25)
		addBloomEffect('camGame', 0.25)
	end
	if stepReached(7168) then
		cameraFlash('camOther', 'ffffff', 0.7)
		clearEffects('camHUD')
		clearEffects('camGame')
		setProperty('dad.alpha', 0)
	end
	if stepReached(7424) then
		doTweenAlpha('fadeOut', 'flash', 1, (240/songBpm) * 16, 'linear')
	end
end

function onUpdate(elapsed)
	stepHits()
	lastPos = getSongPosition()
end
