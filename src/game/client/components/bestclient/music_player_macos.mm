#include "music_player_provider.h"

#import <Foundation/Foundation.h>

#include <algorithm>
#include <cmath>

@interface NSObject (BCMediaRemote)
+ (id)localNowPlayingItem;
+ (id)localNowPlayingPlayerPath;
+ (id)localRouteController;
- (NSDictionary *)nowPlayingInfo;
- (id)client;
- (NSString *)displayName;
- (void)sendCommand:(int)Command options:(NSDictionary *)pOptions completion:(id)pCompletion;
@end

namespace BestClientMusic
{
	namespace
	{
		enum class EMediaCommand
		{
			TOGGLE_PLAY_PAUSE = 2,
			NEXT = 4,
			PREVIOUS = 5,
		};

		std::string ReadString(id pValue)
		{
			const char *pText = [pValue isKindOfClass:[NSString class]] ? [pValue UTF8String] : nullptr;
			return pText ? pText : "";
		}

		double ReadNumber(id pValue)
		{
			return [pValue isKindOfClass:[NSNumber class]] ? [pValue doubleValue] : 0.0;
		}

		int64_t Milliseconds(double Seconds)
		{
			const double Value = Seconds * 1000.0;
			if(!std::isfinite(Value) || Value <= 0.0 || Value >= static_cast<double>(INT64_MAX))
				return 0;
			return static_cast<int64_t>(Value);
		}

		void SetPlaybackTime(SNowPlayingSnapshot &Out, double Duration, double Position, double Rate, double Age)
		{
			const bool Playing = std::isfinite(Rate) && Rate > 0.0;
			Out.m_PlaybackState = Playing ? EMusicPlaybackState::PLAYING : EMusicPlaybackState::PAUSED;
			Out.m_DurationMs = Milliseconds(Duration);
			if(Playing && Position >= 0.0)
				Position += Rate * std::max(0.0, Age);
			Out.m_PositionMs = Milliseconds(Position);
			if(Out.m_DurationMs > 0)
				Out.m_PositionMs = std::min(Out.m_PositionMs, Out.m_DurationMs);
		}

		void ReadArtwork(NSDictionary *pInfo, SNowPlayingSnapshot &Out)
		{
			Out.m_Art.m_Key = Out.m_ServiceId + "|" + Out.m_Title + "|" + Out.m_Artist + "|" + Out.m_Album;
			NSData *pArt = pInfo[@"kMRMediaRemoteNowPlayingInfoArtworkData"];
			if(![pArt isKindOfClass:[NSData class]] || !pArt.length || pArt.length > MUSIC_ART_MAX_BYTES || !pArt.bytes)
				return;

			const auto *pBytes = static_cast<const unsigned char *>(pArt.bytes);
			Out.m_Art.m_Type = SMusicArt::EType::BYTES;
			Out.m_Art.m_Key += "|" + std::to_string(pArt.length);
			Out.m_Art.m_vBytes.assign(pBytes, pBytes + pArt.length);
		}

		class CMacNowPlayingProvider final : public IMusicPlaybackProvider
		{
			Class m_Request = Nil;
			Class m_Controller = Nil;

			std::string ServiceId() const
			{
				if([m_Request respondsToSelector:@selector(localNowPlayingPlayerPath)])
				{
					id pPath = [m_Request localNowPlayingPlayerPath];
					id pClient = [pPath respondsToSelector:@selector(client)] ? [pPath client] : nil;
					if([pClient respondsToSelector:@selector(displayName)])
						return ReadString([pClient displayName]);
				}
				return "macOS";
			}

			void SendCommand(EMediaCommand Command) const
			{
				@autoreleasepool
				{
					@try
					{
						id pController = [m_Controller localRouteController];
						if([pController respondsToSelector:@selector(sendCommand:options:completion:)])
							[pController sendCommand:static_cast<int>(Command) options:@{} completion:nil];
					}
					@catch(NSException *)
					{
						return;
					}
				}
			}

		public:
			CMacNowPlayingProvider()
			{
				@autoreleasepool
				{
					if(![[NSBundle bundleWithPath:@"/System/Library/PrivateFrameworks/MediaRemote.framework"] load])
						return;
					Class Request = NSClassFromString(@"MRNowPlayingRequest");
					if([Request respondsToSelector:@selector(localNowPlayingItem)])
						m_Request = Request;
					Class Controller = NSClassFromString(@"MRNowPlayingController");
					if([Controller respondsToSelector:@selector(localRouteController)] &&
						[Controller instancesRespondToSelector:@selector(sendCommand:options:completion:)])
						m_Controller = Controller;
				}
			}

			bool Poll(SNowPlayingSnapshot &Out) override
			{
				Out = SNowPlayingSnapshot();
				if(!m_Request)
					return false;

				@autoreleasepool
				{
					@try
					{
						id pItem = [m_Request localNowPlayingItem];
						if(![pItem respondsToSelector:@selector(nowPlayingInfo)])
							return false;
						NSDictionary *pInfo = [pItem nowPlayingInfo];
						if(![pInfo isKindOfClass:[NSDictionary class]])
							return false;

						Out.m_Title = ReadString(pInfo[@"kMRMediaRemoteNowPlayingInfoTitle"]);
						Out.m_Artist = ReadString(pInfo[@"kMRMediaRemoteNowPlayingInfoArtist"]);
						Out.m_Album = ReadString(pInfo[@"kMRMediaRemoteNowPlayingInfoAlbum"]);
						if(Out.m_Title.empty() && Out.m_Artist.empty() && Out.m_Album.empty())
							return false;
						Out.m_ServiceId = ServiceId();
						const double Duration = ReadNumber(pInfo[@"kMRMediaRemoteNowPlayingInfoDuration"]);
						const double Rate = ReadNumber(pInfo[@"kMRMediaRemoteNowPlayingInfoPlaybackRate"]);
						id pElapsed = pInfo[@"kMRMediaRemoteNowPlayingInfoElapsedTime"];
						NSDate *pTimestamp = pInfo[@"kMRMediaRemoteNowPlayingInfoTimestamp"];
						const bool HasAnchor = [pElapsed isKindOfClass:[NSNumber class]] && [pTimestamp isKindOfClass:[NSDate class]];
						SetPlaybackTime(Out, Duration, ReadNumber(pElapsed), Rate, HasAnchor ? -[pTimestamp timeIntervalSinceNow] : 0.0);
						ReadArtwork(pInfo, Out);

						Out.m_CanPrev = Out.m_CanPlayPause = Out.m_CanNext = m_Controller != Nil;
						Out.m_Valid = true;
						return true;
					}
					@catch(NSException *)
					{
						Out = SNowPlayingSnapshot();
						return false;
					}
				}
			}

			void Previous() override { SendCommand(EMediaCommand::PREVIOUS); }
			void PlayPause() override { SendCommand(EMediaCommand::TOGGLE_PLAY_PAUSE); }
			void Next() override { SendCommand(EMediaCommand::NEXT); }
		};
	}

	std::unique_ptr<IMusicPlaybackProvider> CreateMacNowPlayingProvider()
	{
		return std::make_unique<CMacNowPlayingProvider>();
	}
}
